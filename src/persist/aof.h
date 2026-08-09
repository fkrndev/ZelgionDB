/*
 * aof.h — Append-Only File persistence for ZelgionDB
 *
 * Every write command (SET, DEL, EXPIRE, INCR, HSET, HDEL, LPUSH, RPOP,
 * ENQUEUE, DEQUEUE, ACK, FAIL) is appended to a file. On restart, the
 * file is replayed to restore the database state.
 *
 * Two modes:
 *   - "always":  fsync after every write (safe, slow)
 *   - "everysec": fsync once per second (default, balanced)
 *   - "no":       never fsync (fast, may lose data on crash)
 */
#ifndef ZELGION_AOF_H
#define ZELGION_AOF_H

#include "../sds.h"
#include "../resp.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

/* Forward declaration to avoid circular include. */
struct zelgion_db;

typedef enum {
    AOF_FSYNC_ALWAYS = 0,
    AOF_FSYNC_EVERYSEC,
    AOF_FSYNC_NO,
} aof_fsync_mode;

typedef struct aof_state {
    FILE       *fp;            /* open file handle */
    sds         path;          /* file path */
    aof_fsync_mode fsync_mode; /* fsync policy */
    size_t      bytes_written; /* since last fsync */
    uint64_t    last_fsync_ms; /* last fsync timestamp */
    bool        enabled;
} aof_state;

aof_state *aof_create(const char *path, aof_fsync_mode mode);
void       aof_destroy(aof_state *aof);

/* Append a command (RESP-encoded) to the AOF file.
 * Only call this for write commands. */
bool aof_append(aof_state *aof, resp_value **argv, int argc);

/* Flush + fsync (based on mode). Called after each command or periodically. */
void aof_maybe_fsync(aof_state *aof);

/* Replay AOF file into a fresh database. Returns number of commands replayed. */
int  aof_replay(const char *path, struct zelgion_db *db);

/* Rewrite AOF file (compact). Creates a temp file, writes current state, renames. */
bool aof_rewrite(aof_state *aof, struct zelgion_db *db);

#endif /* ZELGION_AOF_H */
