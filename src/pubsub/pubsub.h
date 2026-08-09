/*
 * pubsub.h — Pub/Sub for ZelgionDB
 */
#ifndef ZELGION_PUBSUB_H
#define ZELGION_PUBSUB_H

#include "../sds.h"
#include "../net/server.h"

/* Subscribe a client to a channel. */
void pubsub_subscribe(zelgion_server *srv, socket_t client, const sds channel);

/* Unsubscribe a client from a channel. */
void pubsub_unsubscribe(zelgion_server *srv, socket_t client, const sds channel);

/* Publish a message to all subscribers of a channel. Returns receiver count. */
int  pubsub_publish(zelgion_server *srv, const sds channel, const sds message);

/* Get list of active channels (JSON array string, caller frees). */
sds  pubsub_list_channels(void);

/* Get subscriber count for a channel. */
int  pubsub_channel_count(const sds channel);

#endif /* ZELGION_PUBSUB_H */
