/*
 * db.h — ZelgionDB core database
 *
 * Holds the main key-value store plus expiry tracking.
 * Values are typed (string, hash, list) so we can support multiple
 * data structures in a single dict.
 */
#ifndef ZELGION_DB_H
#define ZELGION_DB_H

#include "sds.h"
#include "dict.h"
#include "persist/aof.h"
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#ifdef _WIN32
#include <winsock2.h>
typedef SOCKET socket_t;
#else
typedef int socket_t;
#endif

/* Value types stored in the main dict. */
typedef enum {
    VAL_STRING = 1,
    VAL_HASH,
    VAL_LIST,
} val_type;

typedef struct {
    val_type type;
    union {
        sds   string;     /* VAL_STRING */
        dict *hash;       /* VAL_HASH   */
        /* VAL_LIST: linked list of sds nodes */
    } u;
    /* Linked list for LIST type. */
    struct list_node *list_head;
    struct list_node *list_tail;
    size_t list_len;
    /* Expiry: 0 = no expiry, else absolute time in ms since epoch. */
    uint64_t expires_at;
} db_value;

typedef struct zelgion_db {
    dict       *keys;          /* main key → db_value */
    dict       *expires;       /* key → uint64_t* (absolute ms) for fast expiry scan */
    size_t      key_count;
    /* Stats */
    uint64_t    total_commands;
    uint64_t    total_connections;
    uint64_t    bytes_read;
    uint64_t    bytes_written;
    /* AOF persistence */
    struct aof_state *aof;     /* NULL if AOF disabled */
} zelgion_db;

zelgion_db *db_create(void);
void        db_destroy(zelgion_db *db);

/* String commands */
bool  db_set(zelgion_db *db, const sds key, const sds value, long long ttl_ms);
sds   db_get(zelgion_db *db, const sds key);     /* NULL if missing/expired */
bool  db_del(zelgion_db *db, const sds key);
bool  db_exists(zelgion_db *db, const sds key);
bool  db_expire(zelgion_db *db, const sds key, long long ttl_ms);
long long db_incr(zelgion_db *db, const sds key, long long by); /* returns new value or LLONG_MIN on error */

/* Hash commands */
bool  db_hset(zelgion_db *db, const sds key, const sds field, const sds value);
sds   db_hget(zelgion_db *db, const sds key, const sds field);
bool  db_hdel(zelgion_db *db, const sds key, const sds field);

/* List commands */
long long db_lpush(zelgion_db *db, const sds key, const sds value);  /* returns new len */
sds   db_rpop(zelgion_db *db, const sds key);                         /* NULL if empty */

/* Expire scan — remove expired keys. Returns number removed. */
size_t db_expire_scan(zelgion_db *db);

/* Stats helpers */
void  db_record_command(zelgion_db *db);

/* Iterate all keys (for dashboard). */
typedef bool (*db_iter_fn)(const sds key, void *userdata);
void  db_foreach_key(zelgion_db *db, db_iter_fn fn, void *userdata);

/* Get the type of a key's value. Returns "string", "hash", "list", or NULL. */
const char *db_key_type(zelgion_db *db, const sds key);

#endif /* ZELGION_DB_H */
