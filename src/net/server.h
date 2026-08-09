/*
 * server.h — TCP server for ZelgionDB
 *
 * Cross-platform (Windows Winsock + Linux/macOS POSIX) using select().
 * Each client connection has its own read buffer for incremental RESP parsing.
 */
#ifndef ZELGION_SERVER_H
#define ZELGION_SERVER_H

#include "../sds.h"
#include "../resp.h"
#include <stdbool.h>
#include <stddef.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET socket_t;
#define INVALID_SOCK INVALID_SOCKET
#else
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
typedef int socket_t;
#define INVALID_SOCK (-1)
#endif

/* Forward declarations */
typedef struct zelgion_db zelgion_db;
typedef struct zelgion_server zelgion_server;

/* Callback: called when a complete RESP command is parsed.
 * Returns an sds buffer to send back to the client (or NULL for no reply). */
typedef sds (*command_handler_fn)(zelgion_db *db, zelgion_server *srv,
                                   socket_t client, resp_value **argv, int argc);

zelgion_server *server_create(zelgion_db *db, command_handler_fn handler);
void  server_destroy(zelgion_server *srv);
bool  server_start(zelgion_server *srv, const char *host, int port);
void  server_run(zelgion_server *srv);   /* blocking event loop */
void  server_stop(zelgion_server *srv);

/* Send data to a specific client. */
void  server_send(zelgion_server *srv, socket_t client, const char *data, size_t len);

/* Broadcast to all subscribers of a channel (for pub/sub). */
void  server_broadcast(zelgion_server *srv, socket_t *clients, int count,
                       const char *data, size_t len);

/* Get array of all connected client sockets (for pub/sub inspection). */
socket_t *server_get_clients(zelgion_server *srv, int *out_count);

#endif /* ZELGION_SERVER_H */
