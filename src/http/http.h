/*
 * http.h — Embedded HTTP server for ZelgionDB dashboard
 *
 * Serves the dashboard UI (static files) and a REST API for
 * inspecting keys, queues, and stats.
 */
#ifndef ZELGION_HTTP_H
#define ZELGION_HTTP_H

#include "../db.h"
#include <stdbool.h>

typedef struct http_server http_server;

http_server *http_create(zelgion_db *db, const char *dashboard_dir);
void  http_destroy(http_server *hs);
bool  http_start(http_server *hs, const char *host, int port);
void  http_run_once(http_server *hs);  /* non-blocking, call in main loop */
void  http_stop(http_server *hs);

/* Blocking loop — call from a thread. */
void  http_run_loop(http_server *hs);

#endif /* ZELGION_HTTP_H */
