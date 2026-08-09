/*
 * server.c — TCP server implementation (select-based, cross-platform)
 */
#include "server.h"
#include "../db.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#ifdef _WIN32
#pragma comment(lib, "ws2_32.lib")
#define CLOSE_SOCKET closesocket
#define SOCK_ERR SOCKET_ERROR
#else
#include <unistd.h>
#include <errno.h>
#define CLOSE_SOCKET close
#define SOCK_ERR (-1)
#endif

#define MAX_CLIENTS 1024
#define READ_BUF_SIZE 65536

typedef struct {
    socket_t  fd;
    sds       rbuf;    /* read buffer (incremental RESP parsing) */
    bool      active;
} client_conn;

struct zelgion_server {
    socket_t           listen_fd;
    client_conn        clients[MAX_CLIENTS];
    int                max_fd;
    zelgion_db        *db;
    command_handler_fn handler;
    bool               running;
#ifdef _WIN32
    bool               wsa_init;
#endif
};

zelgion_server *server_create(zelgion_db *db, command_handler_fn handler) {
    zelgion_server *srv = (zelgion_server *)calloc(1, sizeof(zelgion_server));
    if (!srv) return NULL;
    srv->listen_fd = INVALID_SOCK;
    srv->db = db;
    srv->handler = handler;
    srv->running = false;
    for (int i = 0; i < MAX_CLIENTS; i++) {
        srv->clients[i].fd = INVALID_SOCK;
        srv->clients[i].rbuf = NULL;
        srv->clients[i].active = false;
    }
#ifdef _WIN32
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) == 0) {
        srv->wsa_init = true;
    }
#endif
    return srv;
}

void server_destroy(zelgion_server *srv) {
    if (!srv) return;
    server_stop(srv);
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (srv->clients[i].active) {
            CLOSE_SOCKET(srv->clients[i].fd);
            if (srv->clients[i].rbuf) sds_free(srv->clients[i].rbuf);
        }
    }
#ifdef _WIN32
    if (srv->wsa_init) WSACleanup();
#endif
    free(srv);
}

bool server_start(zelgion_server *srv, const char *host, int port) {
    srv->listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (srv->listen_fd == INVALID_SOCK) return false;

    /* Allow address reuse. */
    int opt = 1;
#ifdef _WIN32
    setsockopt(srv->listen_fd, SOL_SOCKET, SO_REUSEADDR, (const char *)&opt, sizeof(opt));
#else
    setsockopt(srv->listen_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
#endif

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((u_short)port);
    if (host && strcmp(host, "0.0.0.0") != 0) {
        inet_pton(AF_INET, host, &addr.sin_addr);
    } else {
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
    }

    if (bind(srv->listen_fd, (struct sockaddr *)&addr, sizeof(addr)) == SOCK_ERR) {
        CLOSE_SOCKET(srv->listen_fd);
        srv->listen_fd = INVALID_SOCK;
        return false;
    }
    if (listen(srv->listen_fd, 128) == SOCK_ERR) {
        CLOSE_SOCKET(srv->listen_fd);
        srv->listen_fd = INVALID_SOCK;
        return false;
    }
    return true;
}

static int find_slot(zelgion_server *srv, socket_t fd) {
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (srv->clients[i].active && srv->clients[i].fd == fd) return i;
    }
    return -1;
}

static int find_free_slot(zelgion_server *srv) {
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (!srv->clients[i].active) return i;
    }
    return -1;
}

static void disconnect_client(zelgion_server *srv, int slot) {
    if (slot < 0 || slot >= MAX_CLIENTS) return;
    if (!srv->clients[slot].active) return;
    CLOSE_SOCKET(srv->clients[slot].fd);
    if (srv->clients[slot].rbuf) {
        sds_free(srv->clients[slot].rbuf);
        srv->clients[slot].rbuf = NULL;
    }
    srv->clients[slot].fd = INVALID_SOCK;
    srv->clients[slot].active = false;
}

static void handle_client_data(zelgion_server *srv, int slot) {
    client_conn *c = &srv->clients[slot];
    char buf[READ_BUF_SIZE];
#ifdef _WIN32
    int n = recv(c->fd, buf, READ_BUF_SIZE, 0);
#else
    ssize_t n = read(c->fd, buf, READ_BUF_SIZE);
#endif
    if (n <= 0) {
        disconnect_client(srv, slot);
        return;
    }
    /* Append to client's read buffer. */
    if (!c->rbuf) c->rbuf = sds_empty();
    c->rbuf = sds_catlen(c->rbuf, buf, (size_t)n);

    /* Try to parse complete RESP commands. */
    for (;;) {
        resp_value *cmd = NULL;
        int consumed = resp_parse(c->rbuf, SDS_LEN(c->rbuf), &cmd);
        if (consumed <= 0) {
            if (consumed < 0) {
                /* Parse error — send error and disconnect. */
                sds err = resp_write_error(sds_empty(), "protocol error");
                server_send(srv, c->fd, err, SDS_LEN(err));
                sds_free(err);
                disconnect_client(srv, slot);
            }
            break; /* incomplete or error — wait for more data */
        }
        /* We have a complete command. */
        if (cmd && cmd->type == RESP_ARRAY && cmd->count > 0) {
            sds reply = srv->handler(srv->db, srv, c->fd,
                                     cmd->elements, (int)cmd->count);
            if (reply) {
                server_send(srv, c->fd, reply, SDS_LEN(reply));
                sds_free(reply);
            }
        }
        resp_free(cmd);
        /* Remove consumed bytes from buffer. */
        size_t remaining = SDS_LEN(c->rbuf) - (size_t)consumed;
        if (remaining > 0) {
            memmove(c->rbuf, c->rbuf + consumed, remaining);
        }
        SDS_LEN(c->rbuf) = (uint32_t)remaining;
        c->rbuf[remaining] = '\0';
    }
}

void server_run(zelgion_server *srv) {
    srv->running = true;
    fd_set read_fds;
    struct timeval tv;

    while (srv->running) {
        FD_ZERO(&read_fds);
        FD_SET(srv->listen_fd, &read_fds);
        int maxfd = (int)srv->listen_fd;
        for (int i = 0; i < MAX_CLIENTS; i++) {
            if (srv->clients[i].active) {
#ifdef _WIN32
                FD_SET(srv->clients[i].fd, &read_fds);
#else
                FD_SET(srv->clients[i].fd, &read_fds);
                if (srv->clients[i].fd > maxfd) maxfd = srv->clients[i].fd;
#endif
            }
        }
        tv.tv_sec = 0;
        tv.tv_usec = 100000; /* 100ms — allows periodic tasks */
        int ready = select(maxfd + 1, &read_fds, NULL, NULL, &tv);
        if (ready < 0) continue;
        if (ready == 0) continue; /* timeout */

        /* New connection? */
        if (FD_ISSET(srv->listen_fd, &read_fds)) {
            struct sockaddr_in caddr;
            socklen_t clen = sizeof(caddr);
            socket_t cfd = accept(srv->listen_fd, (struct sockaddr *)&caddr, &clen);
            if (cfd != INVALID_SOCK) {
                int slot = find_free_slot(srv);
                if (slot >= 0) {
                    srv->clients[slot].fd = cfd;
                    srv->clients[slot].rbuf = NULL;
                    srv->clients[slot].active = true;
                } else {
                    CLOSE_SOCKET(cfd); /* too many clients */
                }
            }
        }

        /* Data from existing clients? */
        for (int i = 0; i < MAX_CLIENTS; i++) {
            if (srv->clients[i].active && FD_ISSET(srv->clients[i].fd, &read_fds)) {
                handle_client_data(srv, i);
            }
        }
    }
}

void server_stop(zelgion_server *srv) {
    srv->running = false;
    if (srv->listen_fd != INVALID_SOCK) {
        CLOSE_SOCKET(srv->listen_fd);
        srv->listen_fd = INVALID_SOCK;
    }
}

void server_send(zelgion_server *srv, socket_t client, const char *data, size_t len) {
    (void)srv;
#ifdef _WIN32
    send(client, data, (int)len, 0);
#else
    write(client, data, len);
#endif
}

void server_broadcast(zelgion_server *srv, socket_t *clients, int count,
                      const char *data, size_t len) {
    for (int i = 0; i < count; i++) {
        server_send(srv, clients[i], data, len);
    }
}

socket_t *server_get_clients(zelgion_server *srv, int *out_count) {
    *out_count = 0;
    socket_t *list = (socket_t *)malloc(MAX_CLIENTS * sizeof(socket_t));
    if (!list) return NULL;
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (srv->clients[i].active) {
            list[(*out_count)++] = srv->clients[i].fd;
        }
    }
    return list;
}
