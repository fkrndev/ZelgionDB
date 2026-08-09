/*
 * commands.c — Command dispatcher implementation
 */
#include "commands.h"
#include "queue/queue.h"
#include "pubsub/pubsub.h"
#include "persist/aof.h"

#include <string.h>
#include <stdlib.h>
#include <stdio.h>

/* Case-insensitive string compare for command names. */
static int ci_cmp(const char *a, const char *b) {
    while (*a && *b) {
        int ca = *a++, cb = *b++;
        if (ca >= 'a' && ca <= 'z') ca -= 32;
        if (cb >= 'a' && cb <= 'z') cb -= 32;
        if (ca != cb) return ca - cb;
    }
    return *a - *b;
}

/* Get string from a RESP argument (works for BULK and STRING). */
static const char *arg_str(resp_value *v, size_t *out_len) {
    if (!v) return NULL;
    if (v->type == RESP_BULK || v->type == RESP_STRING) {
        if (out_len) *out_len = SDS_LEN(v->data);
        return v->data;
    }
    return NULL;
}

/* Check if a command modifies state (should be logged to AOF). */
static bool is_write_command(const char *cmd) {
    static const char *readonly[] = {
        "GET", "HGET", "EXISTS", "DBSIZE", "INFO", "PING", "ECHO",
        "SUBSCRIBE", "UNSUBSCRIBE", "PSUBSCRIBE", "PUNSUBSCRIBE",
        "PUBLISH", NULL
    };
    for (int i = 0; readonly[i]; i++) {
        if (ci_cmp(cmd, readonly[i]) == 0) return false;
    }
    return true;
}

/* Log command to AOF if enabled and it's a write command. */
static void aof_log(zelgion_db *db, const char *cmd, resp_value **argv, int argc) {
    if (!db->aof || !db->aof->enabled) return;
    if (!is_write_command(cmd)) return;
    aof_append(db->aof, argv, argc);
}

sds commands_dispatch(zelgion_db *db, zelgion_server *srv, socket_t client,
                      resp_value **argv, int argc) {
    if (argc < 1 || !argv[0]) {
        return resp_write_error(sds_empty(), "empty command");
    }
    size_t cmdlen = 0;
    const char *cmd = arg_str(argv[0], &cmdlen);
    if (!cmd) return resp_write_error(sds_empty(), "invalid command");

    db_record_command(db);

    /* Log to AOF before executing (so we capture intent even if it fails). */
    aof_log(db, cmd, argv, argc);

    /* --- PING --- */
    if (ci_cmp(cmd, "PING") == 0) {
        if (argc >= 2) {
            size_t blen;
            const char *b = arg_str(argv[1], &blen);
            if (b) return resp_write_bulk(sds_empty(), b, blen);
        }
        return resp_write_string(sds_empty(), "PONG");
    }

    /* --- ECHO --- */
    if (ci_cmp(cmd, "ECHO") == 0) {
        if (argc < 2) return resp_write_error(sds_empty(), "wrong number of args");
        size_t blen;
        const char *b = arg_str(argv[1], &blen);
        return resp_write_bulk(sds_empty(), b, blen);
    }

    /* --- SET key value [EX seconds] --- */
    if (ci_cmp(cmd, "SET") == 0) {
        if (argc < 3) return resp_write_error(sds_empty(), "wrong number of args for SET");
        size_t klen, vlen;
        const char *k = arg_str(argv[1], &klen);
        const char *v = arg_str(argv[2], &vlen);
        long long ttl_ms = 0;
        /* Parse optional EX/PX. */
        for (int i = 3; i < argc - 1; i++) {
            size_t olen;
            const char *opt = arg_str(argv[i], &olen);
            if (ci_cmp(opt, "EX") == 0) {
                size_t slen;
                const char *sval = arg_str(argv[i + 1], &slen);
                ttl_ms = strtoll(sval, NULL, 10) * 1000;
                i++;
            } else if (ci_cmp(opt, "PX") == 0) {
                size_t slen;
                const char *sval = arg_str(argv[i + 1], &slen);
                ttl_ms = strtoll(sval, NULL, 10);
                i++;
            }
        }
        sds key = sds_new(k, klen);
        sds val = sds_new(v, vlen);
        bool ok = db_set(db, key, val, ttl_ms);
        sds_free(key);
        sds_free(val);
        return ok ? resp_write_string(sds_empty(), "OK")
                  : resp_write_error(sds_empty(), "SET failed");
    }

    /* --- GET key --- */
    if (ci_cmp(cmd, "GET") == 0) {
        if (argc < 2) return resp_write_error(sds_empty(), "wrong number of args for GET");
        size_t klen;
        const char *k = arg_str(argv[1], &klen);
        sds key = sds_new(k, klen);
        sds val = db_get(db, key);
        sds_free(key);
        if (!val) return resp_write_nil(sds_empty());
        sds out = resp_write_bulk(sds_empty(), val, SDS_LEN(val));
        sds_free(val);
        return out;
    }

    /* --- DEL key [key...] --- */
    if (ci_cmp(cmd, "DEL") == 0) {
        if (argc < 2) return resp_write_error(sds_empty(), "wrong number of args for DEL");
        long long deleted = 0;
        for (int i = 1; i < argc; i++) {
            size_t klen;
            const char *k = arg_str(argv[i], &klen);
            sds key = sds_new(k, klen);
            if (db_del(db, key)) deleted++;
            sds_free(key);
        }
        return resp_write_integer(sds_empty(), deleted);
    }

    /* --- EXISTS key [key...] --- */
    if (ci_cmp(cmd, "EXISTS") == 0) {
        if (argc < 2) return resp_write_error(sds_empty(), "wrong number of args for EXISTS");
        long long count = 0;
        for (int i = 1; i < argc; i++) {
            size_t klen;
            const char *k = arg_str(argv[i], &klen);
            sds key = sds_new(k, klen);
            if (db_exists(db, key)) count++;
            sds_free(key);
        }
        return resp_write_integer(sds_empty(), count);
    }

    /* --- EXPIRE key seconds --- */
    if (ci_cmp(cmd, "EXPIRE") == 0) {
        if (argc < 3) return resp_write_error(sds_empty(), "wrong number of args for EXPIRE");
        size_t klen, slen;
        const char *k = arg_str(argv[1], &klen);
        const char *s = arg_str(argv[2], &slen);
        long long ttl = strtoll(s, NULL, 10) * 1000;
        sds key = sds_new(k, klen);
        bool ok = db_expire(db, key, ttl);
        sds_free(key);
        return resp_write_integer(sds_empty(), ok ? 1 : 0);
    }

    /* --- INCR key / DECR key / INCRBY key n / DECRBY key n --- */
    if (ci_cmp(cmd, "INCR") == 0 || ci_cmp(cmd, "DECR") == 0 ||
        ci_cmp(cmd, "INCRBY") == 0 || ci_cmp(cmd, "DECRBY") == 0) {
        if (argc < 2) return resp_write_error(sds_empty(), "wrong number of args");
        long long by = 1;
        bool decr = (ci_cmp(cmd, "DECR") == 0 || ci_cmp(cmd, "DECRBY") == 0);
        if (ci_cmp(cmd, "INCRBY") == 0 || ci_cmp(cmd, "DECRBY") == 0) {
            if (argc < 3) return resp_write_error(sds_empty(), "wrong number of args");
            size_t slen;
            const char *s = arg_str(argv[2], &slen);
            by = strtoll(s, NULL, 10);
        }
        if (decr) by = -by;
        size_t klen;
        const char *k = arg_str(argv[1], &klen);
        sds key = sds_new(k, klen);
        long long result = db_incr(db, key, by);
        sds_free(key);
        if (result == LLONG_MIN)
            return resp_write_error(sds_empty(), "value is not an integer or wrong type");
        return resp_write_integer(sds_empty(), result);
    }

    /* --- HSET key field value --- */
    if (ci_cmp(cmd, "HSET") == 0) {
        if (argc < 4) return resp_write_error(sds_empty(), "wrong number of args for HSET");
        size_t klen, flen, vlen;
        const char *k = arg_str(argv[1], &klen);
        const char *f = arg_str(argv[2], &flen);
        const char *v = arg_str(argv[3], &vlen);
        sds key = sds_new(k, klen);
        sds field = sds_new(f, flen);
        sds val = sds_new(v, vlen);
        bool ok = db_hset(db, key, field, val);
        sds_free(key); sds_free(field); sds_free(val);
        return resp_write_integer(sds_empty(), ok ? 1 : 0);
    }

    /* --- HGET key field --- */
    if (ci_cmp(cmd, "HGET") == 0) {
        if (argc < 3) return resp_write_error(sds_empty(), "wrong number of args for HGET");
        size_t klen, flen;
        const char *k = arg_str(argv[1], &klen);
        const char *f = arg_str(argv[2], &flen);
        sds key = sds_new(k, klen);
        sds field = sds_new(f, flen);
        sds val = db_hget(db, key, field);
        sds_free(key); sds_free(field);
        if (!val) return resp_write_nil(sds_empty());
        sds out = resp_write_bulk(sds_empty(), val, SDS_LEN(val));
        sds_free(val);
        return out;
    }

    /* --- HDEL key field --- */
    if (ci_cmp(cmd, "HDEL") == 0) {
        if (argc < 3) return resp_write_error(sds_empty(), "wrong number of args for HDEL");
        size_t klen, flen;
        const char *k = arg_str(argv[1], &klen);
        const char *f = arg_str(argv[2], &flen);
        sds key = sds_new(k, klen);
        sds field = sds_new(f, flen);
        bool ok = db_hdel(db, key, field);
        sds_free(key); sds_free(field);
        return resp_write_integer(sds_empty(), ok ? 1 : 0);
    }

    /* --- LPUSH key value --- */
    if (ci_cmp(cmd, "LPUSH") == 0) {
        if (argc < 3) return resp_write_error(sds_empty(), "wrong number of args for LPUSH");
        size_t klen, vlen;
        const char *k = arg_str(argv[1], &klen);
        const char *v = arg_str(argv[2], &vlen);
        sds key = sds_new(k, klen);
        sds val = sds_new(v, vlen);
        long long len = db_lpush(db, key, val);
        sds_free(key); sds_free(val);
        if (len < 0) return resp_write_error(sds_empty(), "wrong type");
        return resp_write_integer(sds_empty(), len);
    }

    /* --- RPOP key --- */
    if (ci_cmp(cmd, "RPOP") == 0) {
        if (argc < 2) return resp_write_error(sds_empty(), "wrong number of args for RPOP");
        size_t klen;
        const char *k = arg_str(argv[1], &klen);
        sds key = sds_new(k, klen);
        sds val = db_rpop(db, key);
        sds_free(key);
        if (!val) return resp_write_nil(sds_empty());
        sds out = resp_write_bulk(sds_empty(), val, SDS_LEN(val));
        sds_free(val);
        return out;
    }

    /* --- DBSIZE --- */
    if (ci_cmp(cmd, "DBSIZE") == 0) {
        return resp_write_integer(sds_empty(), (long long)db->key_count);
    }

    /* --- FLUSHDB --- */
    if (ci_cmp(cmd, "FLUSHDB") == 0) {
        /* Re-create the dicts. */
        dict_destroy(db->keys);
        dict_destroy(db->expires);
        db->keys = dict_create(1024, NULL);
        db->expires = dict_create(256, free);
        db->key_count = 0;
        return resp_write_string(sds_empty(), "OK");
    }

    /* --- INFO --- */
    if (ci_cmp(cmd, "INFO") == 0) {
        sds info = sds_catprintf(sds_empty(),
            "# Server\r\n"
            "name:ZelgionDB\r\n"
            "version:0.1.0\r\n"
            "# Stats\r\n"
            "total_commands:%llu\r\n"
            "key_count:%zu\r\n"
            "# Clients\r\n",
            (unsigned long long)db->total_commands,
            db->key_count);
        sds out = resp_write_bulk(sds_empty(), info, SDS_LEN(info));
        sds_free(info);
        return out;
    }

    /* --- Job Queue commands --- */
    if (ci_cmp(cmd, "ENQUEUE") == 0) {
        if (argc < 3) return resp_write_error(sds_empty(), "wrong number of args for ENQUEUE");
        size_t qlen, plen;
        const char *qname = arg_str(argv[1], &qlen);
        const char *payload = arg_str(argv[2], &plen);
        sds q = sds_new(qname, qlen);
        sds p = sds_new(payload, plen);
        sds job_id = queue_enqueue(db, q, p);
        sds_free(q); sds_free(p);
        if (!job_id) return resp_write_error(sds_empty(), "ENQUEUE failed");
        sds out = resp_write_bulk(sds_empty(), job_id, SDS_LEN(job_id));
        sds_free(job_id);
        return out;
    }

    if (ci_cmp(cmd, "DEQUEUE") == 0) {
        if (argc < 2) return resp_write_error(sds_empty(), "wrong number of args for DEQUEUE");
        size_t qlen;
        const char *qname = arg_str(argv[1], &qlen);
        sds q = sds_new(qname, qlen);
        sds job = queue_dequeue(db, q);
        sds_free(q);
        if (!job) return resp_write_nil(sds_empty());
        sds out = resp_write_bulk(sds_empty(), job, SDS_LEN(job));
        sds_free(job);
        return out;
    }

    if (ci_cmp(cmd, "ACK") == 0) {
        if (argc < 3) return resp_write_error(sds_empty(), "wrong number of args for ACK");
        size_t qlen, jlen;
        const char *qname = arg_str(argv[1], &qlen);
        const char *job_id = arg_str(argv[2], &jlen);
        sds q = sds_new(qname, qlen);
        sds j = sds_new(job_id, jlen);
        bool ok = queue_ack(db, q, j);
        sds_free(q); sds_free(j);
        return resp_write_integer(sds_empty(), ok ? 1 : 0);
    }

    if (ci_cmp(cmd, "FAIL") == 0) {
        if (argc < 3) return resp_write_error(sds_empty(), "wrong number of args for FAIL");
        size_t qlen, jlen;
        const char *qname = arg_str(argv[1], &qlen);
        const char *job_id = arg_str(argv[2], &jlen);
        sds q = sds_new(qname, qlen);
        sds j = sds_new(job_id, jlen);
        bool ok = queue_fail(db, q, j);
        sds_free(q); sds_free(j);
        return resp_write_integer(sds_empty(), ok ? 1 : 0);
    }

    /* --- Pub/Sub commands --- */
    if (ci_cmp(cmd, "SUBSCRIBE") == 0) {
        if (argc < 2) return resp_write_error(sds_empty(), "wrong number of args for SUBSCRIBE");
        size_t clen;
        const char *channel = arg_str(argv[1], &clen);
        sds ch = sds_new(channel, clen);
        pubsub_subscribe(srv, client, ch);
        sds_free(ch);
        /* Acknowledge subscription. */
        sds out = sds_catprintf(sds_empty(),
            "*3\r\n$9\r\nsubscribe\r\n$%zu\r\n%s\r\n:1\r\n",
            clen, channel);
        return out;
    }

    if (ci_cmp(cmd, "PUBLISH") == 0) {
        if (argc < 3) return resp_write_error(sds_empty(), "wrong number of args for PUBLISH");
        size_t clen, mlen;
        const char *channel = arg_str(argv[1], &clen);
        const char *msg = arg_str(argv[2], &mlen);
        sds ch = sds_new(channel, clen);
        sds m = sds_new(msg, mlen);
        int receivers = pubsub_publish(srv, ch, m);
        sds_free(ch); sds_free(m);
        return resp_write_integer(sds_empty(), receivers);
    }

    /* --- Unknown command --- */
    sds err = sds_catprintf(sds_empty(), "unknown command '%.*s'", (int)cmdlen, cmd);
    sds out = resp_write_error(sds_empty(), err);
    sds_free(err);
    return out;
}
