/*
 * commands.h — Command dispatcher for ZelgionDB
 */
#ifndef ZELGION_COMMANDS_H
#define ZELGION_COMMANDS_H

#include "resp.h"
#include "db.h"
#include "net/server.h"

/* Main command handler — called by server when a complete RESP array arrives. */
sds commands_dispatch(zelgion_db *db, zelgion_server *srv, socket_t client,
                      resp_value **argv, int argc);

#endif /* ZELGION_COMMANDS_H */
