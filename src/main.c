/*
 * main.c — ZelgionDB server entry point
 *
 * Starts two servers:
 *   1. RESP TCP server (default port 6380 — Redis-compatible)
 *   2. HTTP dashboard server (default port 8081)
 *
 * Usage:
 *   zelgiondb [--resp-port 6380] [--http-port 8081] [--host 0.0.0.0]
 */
#include "db.h"
#include "commands.h"
#include "net/server.h"
#include "http/http.h"
#include "persist/aof.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#ifdef _WIN32
#include <winsock2.h>
#include <windows.h>
typedef HANDLE thread_t;
#else
#include <pthread.h>
#include <unistd.h>
typedef pthread_t thread_t;
#endif

/* Thread wrapper for HTTP server loop. */
#ifdef _WIN32
static DWORD WINAPI http_thread_main(LPVOID arg) {
    http_run_loop((http_server *)arg);
    return 0;
}
#else
static void *http_thread_main(void *arg) {
    http_run_loop((http_server *)arg);
    return NULL;
}
#endif

static thread_t start_http_thread(http_server *hs) {
    thread_t t;
#ifdef _WIN32
    t = CreateThread(NULL, 0, http_thread_main, hs, 0, NULL);
#else
    pthread_create(&t, NULL, http_thread_main, hs);
#endif
    return t;
}

static void usage(const char *prog) {
    fprintf(stderr, "Usage: %s [options]\n", prog);
    fprintf(stderr, "Options:\n");
    fprintf(stderr, "  --host <addr>       Bind address (default: 0.0.0.0)\n");
    fprintf(stderr, "  --resp-port <port>  RESP TCP port (default: 6380)\n");
    fprintf(stderr, "  --http-port <port>  HTTP dashboard port (default: 8081)\n");
    fprintf(stderr, "  --dashboard <dir>   Dashboard files directory (default: ./dashboard)\n");
    fprintf(stderr, "  --aof <file>        Enable AOF persistence to <file> (default: off)\n");
    fprintf(stderr, "  --aof-fsync <mode>  always|everysec|no (default: everysec)\n");
    fprintf(stderr, "  --help              Show this help\n");
}

int main(int argc, char **argv) {
    const char *host = "0.0.0.0";
    int resp_port = 6380;
    int http_port = 8081;
    const char *dashboard_dir = "dashboard";
    const char *aof_path = NULL;
    aof_fsync_mode fsync_mode = AOF_FSYNC_EVERYSEC;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            usage(argv[0]);
            return 0;
        } else if (strcmp(argv[i], "--host") == 0 && i + 1 < argc) {
            host = argv[++i];
        } else if (strcmp(argv[i], "--resp-port") == 0 && i + 1 < argc) {
            resp_port = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--http-port") == 0 && i + 1 < argc) {
            http_port = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--dashboard") == 0 && i + 1 < argc) {
            dashboard_dir = argv[++i];
        } else if (strcmp(argv[i], "--aof") == 0 && i + 1 < argc) {
            aof_path = argv[++i];
        } else if (strcmp(argv[i], "--aof-fsync") == 0 && i + 1 < argc) {
            const char *m = argv[++i];
            if (strcmp(m, "always") == 0) fsync_mode = AOF_FSYNC_ALWAYS;
            else if (strcmp(m, "no") == 0) fsync_mode = AOF_FSYNC_NO;
            else fsync_mode = AOF_FSYNC_EVERYSEC;
        }
    }

    zelgion_db *db = db_create();
    if (!db) { fprintf(stderr, "Failed to create database\n"); return 1; }

    /* Load AOF if specified. */
    if (aof_path) {
        printf("Loading AOF: %s ... ", aof_path);
        int replayed = aof_replay(aof_path, db);
        printf("%d commands replayed\n", replayed);

        /* Open AOF for appending. */
        db->aof = aof_create(aof_path, fsync_mode);
        if (!db->aof) {
            fprintf(stderr, "Warning: failed to open AOF for writing — persistence disabled\n");
        }
    }

    zelgion_server *srv = server_create(db, commands_dispatch);
    if (!srv) { fprintf(stderr, "Failed to create RESP server\n"); db_destroy(db); return 1; }
    if (!server_start(srv, host, resp_port)) {
        fprintf(stderr, "Failed to start RESP server on %s:%d\n", host, resp_port);
        server_destroy(srv); db_destroy(db); return 1;
    }

    http_server *hs = http_create(db, dashboard_dir);
    if (!hs) { fprintf(stderr, "Failed to create HTTP server\n"); server_destroy(srv); db_destroy(db); return 1; }
    if (!http_start(hs, host, http_port)) {
        fprintf(stderr, "Failed to start HTTP server on %s:%d\n", host, http_port);
        http_destroy(hs); server_destroy(srv); db_destroy(db); return 1;
    }

    printf("ZelgionDB v0.1.0\n");
    printf("+-------------------------------------+\n");
    printf("|  RESP server:  %s:%d  (redis-cli)  |\n", host, resp_port);
    printf("|  Dashboard:    http://%s:%d      |\n", host, http_port);
    if (db->aof) {
        printf("|  AOF:          %s              |\n", aof_path);
    } else {
        printf("|  AOF:          disabled             |\n");
    }
    printf("+-------------------------------------+\n");
    printf("Press Ctrl+C to stop.\n\n");

    /* Start HTTP server in a background thread. */
    thread_t http_thread = start_http_thread(hs);

    /* Run RESP server in main thread (blocking). */
    server_run(srv);

    /* Cleanup. */
    http_stop(hs);
    server_stop(srv);
#ifdef _WIN32
    WaitForSingleObject(http_thread, 2000);
    CloseHandle(http_thread);
#else
    pthread_join(http_thread, NULL);
#endif
    if (db->aof) aof_destroy(db->aof);
    http_destroy(hs);
    server_destroy(srv);
    db_destroy(db);
    return 0;
}
