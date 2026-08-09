/*
 * http.c — Embedded HTTP server implementation
 *
 * Minimal HTTP/1.1 server using select(). Serves static files from
 * the dashboard directory and a JSON REST API under /api/.
 */
#include "http.h"
#include "../sds.h"
#include "../dict.h"
#include "../pubsub/pubsub.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#define CLOSE_SOCKET closesocket
#define SOCK_ERR SOCKET_ERROR
#pragma comment(lib, "ws2_32.lib")
#else
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#define CLOSE_SOCKET close
#define SOCK_ERR (-1)
#endif

#define MAX_HTTP_CLIENTS 64
#define HTTP_BUF_SIZE 8192

#ifdef _WIN32
#define INVALID_SOCK INVALID_SOCKET
#else
#define INVALID_SOCK (-1)
#endif

/* Minimal cJSON (inline) for JSON serialization. */
static sds json_escape(sds out, const char *s, size_t len) {
    out = sds_cat(out, "\"");
    for (size_t i = 0; i < len; i++) {
        char c = s[i];
        switch (c) {
            case '"':  out = sds_cat(out, "\\\""); break;
            case '\\': out = sds_cat(out, "\\\\"); break;
            case '\n': out = sds_cat(out, "\\n"); break;
            case '\r': out = sds_cat(out, "\\r"); break;
            case '\t': out = sds_cat(out, "\\t"); break;
            default:
                if ((unsigned char)c < 32) {
                    out = sds_catprintf(out, "\\u%04x", c);
                } else {
                    out = sds_catlen(out, &c, 1);
                }
        }
    }
    out = sds_cat(out, "\"");
    return out;
}

struct http_server {
    socket_t listen_fd;
    zelgion_db *db;
    char dashboard_dir[512];
    bool running;
#ifdef _WIN32
    bool wsa_init;
#endif
};

typedef struct {
    char method[8];
    char path[512];
    char query[256];
} http_request;

/* Parse the first line of an HTTP request. */
static bool parse_request_line(const char *buf, http_request *req) {
    memset(req, 0, sizeof(*req));
    /* Find end of first line. */
    const char *eol = strstr(buf, "\r\n");
    if (!eol) return false;
    size_t line_len = eol - buf;
    if (line_len >= 512) return false;
    char line[512];
    memcpy(line, buf, line_len);
    line[line_len] = '\0';
    /* "METHOD PATH HTTP/1.1" */
    char *sp1 = strchr(line, ' ');
    if (!sp1) return false;
    *sp1 = '\0';
    strncpy(req->method, line, sizeof(req->method) - 1);
    char *path_start = sp1 + 1;
    char *sp2 = strchr(path_start, ' ');
    if (!sp2) return false;
    *sp2 = '\0';
    /* Split path and query. */
    char *q = strchr(path_start, '?');
    if (q) {
        *q = '\0';
        strncpy(req->query, q + 1, sizeof(req->query) - 1);
    }
    strncpy(req->path, path_start, sizeof(req->path) - 1);
    return true;
}

static sds build_response(int status, const char *content_type,
                           const char *body, size_t body_len) {
    const char *status_text = "OK";
    switch (status) {
        case 200: status_text = "OK"; break;
        case 404: status_text = "Not Found"; break;
        case 500: status_text = "Internal Server Error"; break;
    }
    sds out = sds_catprintf(sds_empty(),
        "HTTP/1.1 %d %s\r\n"
        "Content-Type: %s\r\n"
        "Content-Length: %zu\r\n"
        "Access-Control-Allow-Origin: *\r\n"
        "Connection: close\r\n"
        "\r\n",
        status, status_text, content_type, body_len);
    out = sds_catlen(out, body, body_len);
    return out;
}

static sds json_response(const char *json, size_t len) {
    return build_response(200, "application/json", json, len);
}

static sds api_stats(zelgion_db *db) {
    sds json = sds_catprintf(sds_empty(),
        "{\"name\":\"ZelgionDB\",\"version\":\"0.1.0\","
        "\"key_count\":%zu,\"total_commands\":%llu,"
        "\"total_connections\":%llu}",
        db->key_count,
        (unsigned long long)db->total_commands,
        (unsigned long long)db->total_connections);
    sds out = json_response(json, SDS_LEN(json));
    sds_free(json);
    return out;
}

/* Iterate callback for listing keys. */
typedef struct {
    sds json;
    int count;
} key_list_ctx;

static bool list_key_cb(const sds key, void *value, void *userdata) {
    (void)value;
    key_list_ctx *ctx = (key_list_ctx *)userdata;
    if (ctx->count > 0) ctx->json = sds_cat(ctx->json, ",");
    ctx->json = json_escape(ctx->json, key, SDS_LEN(key));
    ctx->count++;
    return true;
}

static sds api_keys(zelgion_db *db) {
    sds json = sds_cat(sds_empty(), "[");
    key_list_ctx ctx = { json, 0 };
    dict_foreach(db->keys, list_key_cb, &ctx);
    json = ctx.json;
    json = sds_cat(json, "]");
    sds out = json_response(json, SDS_LEN(json));
    sds_free(json);
    return out;
}

static sds api_get_key(zelgion_db *db, const char *key) {
    sds k = sds_from(key);
    sds val = db_get(db, k);
    if (!val) {
        sds_free(k);
        const char *nf = "{\"error\":\"not found\"}";
        return build_response(404, "application/json", nf, strlen(nf));
    }
    sds json = sds_cat(sds_empty(), "{\"key\":");
    json = json_escape(json, k, SDS_LEN(k));
    json = sds_cat(json, ",\"type\":\"string\",\"value\":");
    json = json_escape(json, val, SDS_LEN(val));
    json = sds_cat(json, "}");
    sds_free(k);
    sds_free(val);
    sds out = json_response(json, SDS_LEN(json));
    sds_free(json);
    return out;
}

/* List queues with pending/processing/failed counts.
 * Queues are stored as lists under __queue:<name>:<status> keys. */
typedef struct {
    sds json;
    int count;
} queue_ctx;

static bool queue_key_cb(const sds key, void *userdata) {
    queue_ctx *ctx = (queue_ctx *)userdata;
    /* Look for keys matching __queue:<name>:pending */
    if (strncmp(key, "__queue:", 8) != 0) return true;
    size_t klen = SDS_LEN(key);
    if (klen < 17) return true; /* too short for __queue:X:pending */
    /* Check if ends with ":pending" */
    const char *suffix = key + klen - 8;
    if (strcmp(suffix, ":pending") != 0) return true;

    /* Extract queue name (between "__queue:" and ":pending"). */
    size_t name_len = klen - 8 - 8; /* minus prefix and suffix */
    sds qname = sds_new(key + 8, name_len);

    if (ctx->count > 0) ctx->json = sds_cat(ctx->json, ",");
    ctx->json = sds_cat(ctx->json, "{\"name\":");
    ctx->json = json_escape(ctx->json, qname, SDS_LEN(qname));
    ctx->json = sds_cat(ctx->json, ",\"status\":\"pending\"}");
    ctx->count++;

    sds_free(qname);
    return true;
}

static sds api_queues(zelgion_db *db) {
    sds json = sds_cat(sds_empty(), "[");
    queue_ctx ctx = { json, 0 };
    db_foreach_key(db, queue_key_cb, &ctx);
    json = ctx.json;
    json = sds_cat(json, "]");
    sds out = json_response(json, SDS_LEN(json));
    sds_free(json);
    return out;
}

static sds api_pubsub_channels(void) {
    sds channels = pubsub_list_channels();
    sds out = json_response(channels, SDS_LEN(channels));
    sds_free(channels);
    return out;
}

/* Serve static file from dashboard directory. */
static sds serve_static_file(const char *dir, const char *path) {
    /* Default to index.html for "/". */
    const char *file_path = path;
    if (strcmp(path, "/") == 0) file_path = "/index.html";

    /* Prevent path traversal. */
    if (strstr(file_path, "..") != NULL) {
        const char *nf = "404 Not Found";
        return build_response(404, "text/plain", nf, strlen(nf));
    }

    char full[1024];
    snprintf(full, sizeof(full), "%s%s", dir, file_path);

    FILE *f = fopen(full, "rb");
    if (!f) {
        const char *nf = "404 Not Found";
        return build_response(404, "text/plain", nf, strlen(nf));
    }
    fseek(f, 0, SEEK_END);
    long fsize = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *body = (char *)malloc(fsize);
    if (!body) { fclose(f); return build_response(500, "text/plain", "err", 3); }
    fread(body, 1, fsize, f);
    fclose(f);

    /* Determine content type. */
    const char *ct = "application/octet-stream";
    const char *ext = strrchr(file_path, '.');
    if (ext) {
        if (strcmp(ext, ".html") == 0) ct = "text/html; charset=utf-8";
        else if (strcmp(ext, ".css") == 0) ct = "text/css";
        else if (strcmp(ext, ".js") == 0) ct = "application/javascript";
        else if (strcmp(ext, ".json") == 0) ct = "application/json";
        else if (strcmp(ext, ".svg") == 0) ct = "image/svg+xml";
        else if (strcmp(ext, ".png") == 0) ct = "image/png";
    }

    sds out = build_response(200, ct, body, (size_t)fsize);
    free(body);
    return out;
}

static sds handle_api(zelgion_db *db, const char *method, const char *path) {
    /* GET /api/stats */
    if (strcmp(method, "GET") == 0 && strcmp(path, "/api/stats") == 0)
        return api_stats(db);

    /* GET /api/keys */
    if (strcmp(method, "GET") == 0 && strcmp(path, "/api/keys") == 0)
        return api_keys(db);

    /* GET /api/key/:key — get key value + type */
    if (strcmp(method, "GET") == 0 && strncmp(path, "/api/key/", 9) == 0)
        return api_get_key(db, path + 9);

    /* DELETE /api/key/:key — delete key */
    if (strcmp(method, "DELETE") == 0 && strncmp(path, "/api/key/", 9) == 0) {
        sds k = sds_from(path + 9);
        bool ok = db_del(db, k);
        sds_free(k);
        const char *r = ok ? "{\"ok\":true}" : "{\"ok\":false,\"error\":\"not found\"}";
        return build_response(ok ? 200 : 404, "application/json", r, strlen(r));
    }

    /* GET /api/queues — list queues with stats */
    if (strcmp(method, "GET") == 0 && strcmp(path, "/api/queues") == 0)
        return api_queues(db);

    /* GET /api/pubsub/channels — list active channels */
    if (strcmp(method, "GET") == 0 && strcmp(path, "/api/pubsub/channels") == 0)
        return api_pubsub_channels();

    const char *nf = "{\"error\":\"not found\"}";
    return build_response(404, "application/json", nf, strlen(nf));
}

static sds handle_request(zelgion_db *db, const char *dashboard_dir, const char *raw) {
    http_request req;
    if (!parse_request_line(raw, &req)) {
        const char *err = "Bad Request";
        return build_response(500, "text/plain", err, strlen(err));
    }
    /* API routes. */
    if (strncmp(req.path, "/api/", 5) == 0) {
        return handle_api(db, req.method, req.path);
    }
    /* Static files. */
    return serve_static_file(dashboard_dir, req.path);
}

http_server *http_create(zelgion_db *db, const char *dashboard_dir) {
    http_server *hs = (http_server *)calloc(1, sizeof(http_server));
    if (!hs) return NULL;
    hs->listen_fd = INVALID_SOCK;
    hs->db = db;
    hs->running = false;
    strncpy(hs->dashboard_dir, dashboard_dir, sizeof(hs->dashboard_dir) - 1);
#ifdef _WIN32
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) == 0) hs->wsa_init = true;
#endif
    return hs;
}

void http_destroy(http_server *hs) {
    if (!hs) return;
    http_stop(hs);
#ifdef _WIN32
    if (hs->wsa_init) WSACleanup();
#endif
    free(hs);
}

bool http_start(http_server *hs, const char *host, int port) {
    hs->listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (hs->listen_fd == INVALID_SOCK) return false;
    int opt = 1;
#ifdef _WIN32
    setsockopt(hs->listen_fd, SOL_SOCKET, SO_REUSEADDR, (const char *)&opt, sizeof(opt));
#else
    setsockopt(hs->listen_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
#endif
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((u_short)port);
    if (host && strcmp(host, "0.0.0.0") != 0)
        inet_pton(AF_INET, host, &addr.sin_addr);
    else
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(hs->listen_fd, (struct sockaddr *)&addr, sizeof(addr)) == SOCK_ERR) {
        CLOSE_SOCKET(hs->listen_fd);
        return false;
    }
    if (listen(hs->listen_fd, 32) == SOCK_ERR) {
        CLOSE_SOCKET(hs->listen_fd);
        return false;
    }
    hs->running = true;
    return true;
}

void http_run_once(http_server *hs) {
    if (!hs->running) return;
    fd_set fds;
    struct timeval tv;
    FD_ZERO(&fds);
    FD_SET(hs->listen_fd, &fds);
    tv.tv_sec = 0;
    tv.tv_usec = 10000; /* 10ms non-blocking */
    int ready = select((int)hs->listen_fd + 1, &fds, NULL, NULL, &tv);
    if (ready <= 0) return;
    if (!FD_ISSET(hs->listen_fd, &fds)) return;

    struct sockaddr_in caddr;
    socklen_t clen = sizeof(caddr);
    socket_t cfd = accept(hs->listen_fd, (struct sockaddr *)&caddr, &clen);
    if (cfd == INVALID_SOCK) return;

    /* Read request (blocking, single read — good enough for dashboard). */
    char buf[HTTP_BUF_SIZE];
#ifdef _WIN32
    int n = recv(cfd, buf, HTTP_BUF_SIZE - 1, 0);
#else
    ssize_t n = read(cfd, buf, HTTP_BUF_SIZE - 1);
#endif
    if (n > 0) {
        buf[n] = '\0';
        sds response = handle_request(hs->db, hs->dashboard_dir, buf);
#ifdef _WIN32
        send(cfd, response, (int)SDS_LEN(response), 0);
#else
        write(cfd, response, SDS_LEN(response));
#endif
        sds_free(response);
    }
    CLOSE_SOCKET(cfd);
}

void http_stop(http_server *hs) {
    hs->running = false;
    if (hs->listen_fd != INVALID_SOCK) {
        CLOSE_SOCKET(hs->listen_fd);
        hs->listen_fd = INVALID_SOCK;
    }
}

void http_run_loop(http_server *hs) {
    while (hs->running) {
        http_run_once(hs);
    }
}
