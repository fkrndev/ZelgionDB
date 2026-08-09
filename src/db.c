/*
 * db.c — ZelgionDB core database implementation
 */
#include "db.h"
#include "sds.h"
#include "dict.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>

/* --- List node (doubly linked) --- */
typedef struct list_node {
    sds value;
    struct list_node *prev;
    struct list_node *next;
} list_node;

static list_node *list_node_new(const sds value) {
    list_node *n = (list_node *)malloc(sizeof(list_node));
    if (!n) return NULL;
    n->value = sds_dup(value);
    n->prev = NULL;
    n->next = NULL;
    return n;
}

static void list_node_free(list_node *n) {
    if (!n) return;
    sds_free(n->value);
    free(n);
}

static void list_free_all(list_node *head) {
    while (head) {
        list_node *next = head->next;
        list_node_free(head);
        head = next;
    }
}

/* --- db_value lifecycle --- */
static void db_value_free(void *ptr) {
    db_value *v = (db_value *)ptr;
    if (!v) return;
    switch (v->type) {
        case VAL_STRING: if (v->u.string) sds_free(v->u.string); break;
        case VAL_HASH:   if (v->u.hash)   dict_destroy(v->u.hash); break;
        case VAL_LIST:   list_free_all(v->list_head); break;
    }
    free(v);
}

static db_value *db_value_new(val_type type) {
    db_value *v = (db_value *)calloc(1, sizeof(db_value));
    if (!v) return NULL;
    v->type = type;
    v->expires_at = 0;
    return v;
}

/* --- Current time in ms --- */
static uint64_t now_ms(void) {
#ifdef _WIN32
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER ul;
    ul.LowPart = ft.dwLowDateTime;
    ul.HighPart = ft.dwHighDateTime;
    /* Convert from 100ns intervals since 1601 to ms since 1970. */
    return (ul.QuadPart / 10000ULL) - 11644473600000ULL;
#else
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000;
#endif
}

/* --- DB create / destroy --- */
zelgion_db *db_create(void) {
    zelgion_db *db = (zelgion_db *)calloc(1, sizeof(zelgion_db));
    if (!db) return NULL;
    db->keys = dict_create(1024, db_value_free);
    db->expires = dict_create(256, free);
    return db;
}

void db_destroy(zelgion_db *db) {
    if (!db) return;
    dict_destroy(db->keys);
    dict_destroy(db->expires);
    free(db);
}

/* Check if a key is expired and remove it if so. */
static bool check_expired(zelgion_db *db, const sds key) {
    db_value *v = (db_value *)dict_get(db->keys, key);
    if (!v) return false;
    if (v->expires_at > 0 && now_ms() >= v->expires_at) {
        dict_del(db->keys, key);
        dict_del(db->expires, key);
        db->key_count--;
        return true;
    }
    return false;
}

/* --- String commands --- */
bool db_set(zelgion_db *db, const sds key, const sds value, long long ttl_ms) {
    db_value *v = db_value_new(VAL_STRING);
    if (!v) return false;
    v->u.string = sds_dup(value);
    if (ttl_ms > 0) v->expires_at = now_ms() + (uint64_t)ttl_ms;
    if (dict_set(db->keys, key, v)) {
        /* If key is new, increment count. */
        if (!dict_has(db->expires, key)) {
            db->key_count++;
        }
        if (ttl_ms > 0) {
            uint64_t *exp = (uint64_t *)malloc(sizeof(uint64_t));
            *exp = v->expires_at;
            dict_set(db->expires, key, exp);
        } else {
            dict_del(db->expires, key);
        }
        return true;
    }
    db_value_free(v);
    return false;
}

sds db_get(zelgion_db *db, const sds key) {
    if (check_expired(db, key)) return NULL;
    db_value *v = (db_value *)dict_get(db->keys, key);
    if (!v || v->type != VAL_STRING) return NULL;
    return sds_dup(v->u.string);
}

bool db_del(zelgion_db *db, const sds key) {
    if (dict_del(db->keys, key)) {
        dict_del(db->expires, key);
        db->key_count--;
        return true;
    }
    return false;
}

bool db_exists(zelgion_db *db, const sds key) {
    if (check_expired(db, key)) return false;
    return dict_has(db->keys, key);
}

bool db_expire(zelgion_db *db, const sds key, long long ttl_ms) {
    if (check_expired(db, key)) return false;
    db_value *v = (db_value *)dict_get(db->keys, key);
    if (!v) return false;
    v->expires_at = now_ms() + (uint64_t)ttl_ms;
    uint64_t *exp = (uint64_t *)malloc(sizeof(uint64_t));
    *exp = v->expires_at;
    dict_set(db->expires, key, exp);
    return true;
}

long long db_incr(zelgion_db *db, const sds key, long long by) {
    if (check_expired(db, key)) {
        /* Key expired — treat as new. */
        long long val = by;
        sds sval = sds_from_longlong(val);
        db_set(db, key, sval, 0);
        sds_free(sval);
        return val;
    }
    db_value *v = (db_value *)dict_get(db->keys, key);
    if (!v) {
        long long val = by;
        sds sval = sds_from_longlong(val);
        db_set(db, key, sval, 0);
        sds_free(sval);
        return val;
    }
    if (v->type != VAL_STRING) return LLONG_MIN;
    /* Parse current value as integer. */
    long long cur = strtoll(v->u.string, NULL, 10);
    cur += by;
    sds_free(v->u.string);
    v->u.string = sds_from_longlong(cur);
    return cur;
}

/* --- Hash commands --- */
static void hash_free_fn(void *ptr) { sds_free((sds)ptr); }

bool db_hset(zelgion_db *db, const sds key, const sds field, const sds value) {
    if (check_expired(db, key)) return false;
    db_value *v = (db_value *)dict_get(db->keys, key);
    if (!v) {
        v = db_value_new(VAL_HASH);
        v->u.hash = dict_create(16, hash_free_fn);
        dict_set(db->keys, key, v);
        db->key_count++;
    }
    if (v->type != VAL_HASH) return false;
    sds val_copy = sds_dup(value);
    return dict_set(v->u.hash, field, val_copy);
}

sds db_hget(zelgion_db *db, const sds key, const sds field) {
    if (check_expired(db, key)) return NULL;
    db_value *v = (db_value *)dict_get(db->keys, key);
    if (!v || v->type != VAL_HASH) return NULL;
    sds val = (sds)dict_get(v->u.hash, field);
    return val ? sds_dup(val) : NULL;
}

bool db_hdel(zelgion_db *db, const sds key, const sds field) {
    if (check_expired(db, key)) return false;
    db_value *v = (db_value *)dict_get(db->keys, key);
    if (!v || v->type != VAL_HASH) return false;
    return dict_del(v->u.hash, field);
}

/* --- List commands --- */
long long db_lpush(zelgion_db *db, const sds key, const sds value) {
    if (check_expired(db, key)) return 0;
    db_value *v = (db_value *)dict_get(db->keys, key);
    if (!v) {
        v = db_value_new(VAL_LIST);
        dict_set(db->keys, key, v);
        db->key_count++;
    }
    if (v->type != VAL_LIST) return -1;
    list_node *n = list_node_new(value);
    if (!n) return -1;
    if (v->list_head == NULL) {
        v->list_head = n;
        v->list_tail = n;
    } else {
        n->next = v->list_head;
        v->list_head->prev = n;
        v->list_head = n;
    }
    v->list_len++;
    return (long long)v->list_len;
}

sds db_rpop(zelgion_db *db, const sds key) {
    if (check_expired(db, key)) return NULL;
    db_value *v = (db_value *)dict_get(db->keys, key);
    if (!v || v->type != VAL_LIST || v->list_len == 0) return NULL;
    list_node *tail = v->list_tail;
    sds result = sds_dup(tail->value);
    if (v->list_head == v->list_tail) {
        v->list_head = NULL;
        v->list_tail = NULL;
    } else {
        v->list_tail = tail->prev;
        v->list_tail->next = NULL;
    }
    list_node_free(tail);
    v->list_len--;
    return result;
}

/* --- Expiry scan --- */
typedef struct {
    zelgion_db *db;
    uint64_t now;
    size_t removed;
} expire_ctx;

static bool expire_cb(const sds key, void *value, void *userdata) {
    expire_ctx *ctx = (expire_ctx *)userdata;
    uint64_t exp = *(uint64_t *)value;
    if (ctx->now >= exp) {
        dict_del(ctx->db->keys, key);
        ctx->removed++;
        return true; /* continue iterating (dict_del handles removal) */
    }
    return true;
}

size_t db_expire_scan(zelgion_db *db) {
    expire_ctx ctx = { db, now_ms(), 0 };
    dict_foreach(db->expires, expire_cb, &ctx);
    db->key_count -= ctx.removed;
    return ctx.removed;
}

void db_record_command(zelgion_db *db) {
    db->total_commands++;
}

/* Adapter struct for db_foreach_key. */
typedef struct {
    db_iter_fn fn;
    void      *userdata;
} db_iter_adapter;

static bool db_iter_wrapper(const sds key, void *value, void *userdata) {
    (void)value;
    db_iter_adapter *a = (db_iter_adapter *)userdata;
    return a->fn(key, a->userdata);
}

void db_foreach_key(zelgion_db *db, db_iter_fn fn, void *userdata) {
    db_iter_adapter adapter = { fn, userdata };
    dict_foreach(db->keys, db_iter_wrapper, &adapter);
}

const char *db_key_type(zelgion_db *db, const sds key) {
    if (check_expired(db, key)) return NULL;
    db_value *v = (db_value *)dict_get(db->keys, key);
    if (!v) return NULL;
    switch (v->type) {
        case VAL_STRING: return "string";
        case VAL_HASH:   return "hash";
        case VAL_LIST:   return "list";
        default:         return "unknown";
    }
}
