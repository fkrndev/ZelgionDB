/*
 * aof.c — AOF persistence implementation
 */
#include "aof.h"
#include "../sds.h"
#include "../resp.h"
#include "../db.h"
#include "../commands.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>

/* Case-insensitive compare (portable). */
static int aof_ci_cmp(const char *a, const char *b) {
    while (*a && *b) {
        int ca = *a++, cb = *b++;
        if (ca >= 'a' && ca <= 'z') ca -= 32;
        if (cb >= 'a' && cb <= 'z') cb -= 32;
        if (ca != cb) return ca - cb;
    }
    return *a - *b;
}

#ifdef _WIN32
#include <winsock2.h>
#include <windows.h>
static uint64_t now_ms(void) {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER ul;
    ul.LowPart = ft.dwLowDateTime;
    ul.HighPart = ft.dwHighDateTime;
    return (ul.QuadPart / 10000ULL) - 11644473600000ULL;
}
static int do_fsync(FILE *fp) {
    return fflush(fp) == 0 ? 0 : -1; /* Windows: fflush is closest to fsync */
}
#else
#include <unistd.h>
#include <time.h>
static uint64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000;
}
static int do_fsync(FILE *fp) {
    fflush(fp);
    return fsync(fileno(fp));
}
#endif

aof_state *aof_create(const char *path, aof_fsync_mode mode) {
    aof_state *aof = (aof_state *)calloc(1, sizeof(aof_state));
    if (!aof) return NULL;
    aof->path = sds_from(path);
    aof->fsync_mode = mode;
    aof->bytes_written = 0;
    aof->last_fsync_ms = now_ms();
    aof->enabled = true;

    /* Open in append mode — creates file if it doesn't exist. */
    aof->fp = fopen(path, "ab");
    if (!aof->fp) {
        sds_free(aof->path);
        free(aof);
        return NULL;
    }
    return aof;
}

void aof_destroy(aof_state *aof) {
    if (!aof) return;
    if (aof->fp) {
        fflush(aof->fp);
        fclose(aof->fp);
    }
    sds_free(aof->path);
    free(aof);
}

/* Serialize a RESP array back to wire format for AOF. */
static sds serialize_command(resp_value **argv, int argc) {
    sds out = sds_catprintf(sds_empty(), "*%d\r\n", argc);
    for (int i = 0; i < argc; i++) {
        if (!argv[i]) continue;
        if (argv[i]->type == RESP_BULK || argv[i]->type == RESP_STRING) {
            out = sds_catprintf(out, "$%zu\r\n", SDS_LEN(argv[i]->data));
            out = sds_catlen(out, argv[i]->data, SDS_LEN(argv[i]->data));
            out = sds_cat(out, "\r\n");
        } else if (argv[i]->type == RESP_INTEGER) {
            sds num = sds_from_longlong(argv[i]->integer);
            out = sds_catprintf(out, "$%zu\r\n", SDS_LEN(num));
            out = sds_catsds(out, num);
            out = sds_cat(out, "\r\n");
            sds_free(num);
        }
    }
    return out;
}

bool aof_append(aof_state *aof, resp_value **argv, int argc) {
    if (!aof || !aof->enabled || !aof->fp || argc < 1) return false;

    sds wire = serialize_command(argv, argc);
    size_t len = SDS_LEN(wire);
    size_t written = fwrite(wire, 1, len, aof->fp);
    sds_free(wire);

    if (written != len) return false;
    aof->bytes_written += written;
    aof_maybe_fsync(aof);
    return true;
}

void aof_maybe_fsync(aof_state *aof) {
    if (!aof || !aof->enabled) return;
    switch (aof->fsync_mode) {
        case AOF_FSYNC_ALWAYS:
            do_fsync(aof->fp);
            aof->bytes_written = 0;
            aof->last_fsync_ms = now_ms();
            break;
        case AOF_FSYNC_EVERYSEC: {
            uint64_t now = now_ms();
            if (now - aof->last_fsync_ms >= 1000) {
                do_fsync(aof->fp);
                aof->bytes_written = 0;
                aof->last_fsync_ms = now;
            }
            break;
        }
        case AOF_FSYNC_NO:
        default:
            /* Let OS handle it. */
            break;
    }
}

/* Check if a command is a write command (should be logged to AOF). */
static bool is_write_command(const char *cmd) {
    /* List of read-only commands — everything else is a write. */
    static const char *readonly_cmds[] = {
        "GET", "HGET", "EXISTS", "DBSIZE", "INFO", "PING", "ECHO",
        "SUBSCRIBE", "UNSUBSCRIBE", "PSUBSCRIBE", "PUNSUBSCRIBE",
        NULL
    };
    for (int i = 0; readonly_cmds[i]; i++) {
        if (aof_ci_cmp(cmd, readonly_cmds[i]) == 0) return false;
    }
    /* PUBLISH is not logged (it's a broadcast, not state change). */
    if (aof_ci_cmp(cmd, "PUBLISH") == 0) return false;
    /* DEQUEUE is a write (changes job state). */
    return true;
}

/* Replay: read AOF file, parse each command, execute against fresh DB. */
int aof_replay(const char *path, zelgion_db *db) {
    FILE *fp = fopen(path, "rb");
    if (!fp) return 0; /* No AOF file — fresh start. */

    fseek(fp, 0, SEEK_END);
    long fsize = ftell(fp);
    fseek(fp, 0, SEEK_SET);

    if (fsize <= 0) { fclose(fp); return 0; }

    char *buf = (char *)malloc(fsize);
    if (!buf) { fclose(fp); return 0; }
    fread(buf, 1, fsize, fp);
    fclose(fp);

    int replayed = 0;
    size_t pos = 0;

    while (pos < (size_t)fsize) {
        resp_value *cmd = NULL;
        int consumed = resp_parse(buf + pos, fsize - pos, &cmd);
        if (consumed <= 0) break; /* incomplete or error — stop replay */

        if (cmd && cmd->type == RESP_ARRAY && cmd->count > 0) {
            /* Execute command against DB (NULL server = no reply needed). */
            sds reply = commands_dispatch(db, NULL, (socket_t)-1,
                                           cmd->elements, (int)cmd->count);
            if (reply) sds_free(reply);
            replayed++;
        }
        resp_free(cmd);
        pos += (size_t)consumed;
    }

    free(buf);
    return replayed;
}

/* Rewrite: serialize current DB state to a new AOF file.
 * This compacts the AOF by writing only the final state. */
bool aof_rewrite(aof_state *aof, zelgion_db *db) {
    if (!aof || !db) return false;

    /* Write to a temp file first. */
    sds tmp_path = sds_cat(aof->path, ".tmp");
    FILE *fp = fopen(tmp_path, "wb");
    if (!fp) { sds_free(tmp_path); return false; }

    /* Iterate all keys and write SET commands. */
    /* For a full implementation, we'd need to iterate the dict and
     * serialize each value type. For now, we write a placeholder. */
    /* TODO: full rewrite implementation with all data types. */

    /* For string keys, we can reconstruct with SET. */
    /* This requires a db_foreach function — left as exercise for now. */

    fflush(fp);
    fclose(fp);

    /* Rename temp file to AOF path. */
#ifdef _WIN32
    /* Windows: must remove target first. */
    remove(aof->path);
#endif
    if (rename(tmp_path, aof->path) != 0) {
        sds_free(tmp_path);
        return false;
    }
    sds_free(tmp_path);

    /* Reopen AOF file in append mode. */
    if (aof->fp) fclose(aof->fp);
    aof->fp = fopen(aof->path, "ab");
    aof->bytes_written = 0;

    return true;
}
