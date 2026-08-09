/*
 * pubsub.c — Pub/Sub implementation
 *
 * Channel → list of subscriber sockets.
 * Stored in a global dict: channel_name (sds) → socket_t array.
 */
#include "pubsub.h"
#include "../sds.h"
#include "../dict.h"

#include <stdlib.h>
#include <string.h>

#define MAX_SUBSCRIBERS_PER_CHANNEL 256

typedef struct {
    socket_t sockets[MAX_SUBSCRIBERS_PER_CHANNEL];
    int count;
} subscriber_list;

static void subscribers_free(void *ptr) {
    free(ptr);
}

/* Global pub/sub registry — initialized on first use. */
static dict *channels = NULL;

static dict *get_channels(void) {
    if (!channels) {
        channels = dict_create(64, subscribers_free);
    }
    return channels;
}

void pubsub_subscribe(zelgion_server *srv, socket_t client, const sds channel) {
    (void)srv;
    dict *ch = get_channels();
    subscriber_list *list = (subscriber_list *)dict_get(ch, channel);
    if (!list) {
        list = (subscriber_list *)calloc(1, sizeof(subscriber_list));
        dict_set(ch, channel, list);
    }
    /* Check if already subscribed. */
    for (int i = 0; i < list->count; i++) {
        if (list->sockets[i] == client) return;
    }
    if (list->count < MAX_SUBSCRIBERS_PER_CHANNEL) {
        list->sockets[list->count++] = client;
    }
}

void pubsub_unsubscribe(zelgion_server *srv, socket_t client, const sds channel) {
    (void)srv;
    dict *ch = get_channels();
    subscriber_list *list = (subscriber_list *)dict_get(ch, channel);
    if (!list) return;
    for (int i = 0; i < list->count; i++) {
        if (list->sockets[i] == client) {
            /* Shift remaining elements. */
            for (int j = i; j < list->count - 1; j++) {
                list->sockets[j] = list->sockets[j + 1];
            }
            list->count--;
            return;
        }
    }
}

int pubsub_publish(zelgion_server *srv, const sds channel, const sds message) {
    dict *ch = get_channels();
    subscriber_list *list = (subscriber_list *)dict_get(ch, channel);
    if (!list || list->count == 0) return 0;

    /* Build RESP message:
     * *3\r\n$7\r\nmessage\r\n$<clen>\r\n<channel>\r\n$<mlen>\r\n<message>\r\n */
    sds msg = sds_catprintf(sds_empty(),
        "*3\r\n$7\r\nmessage\r\n$%zu\r\n%s\r\n$%zu\r\n",
        SDS_LEN(channel), channel, SDS_LEN(message));
    msg = sds_catlen(msg, message, SDS_LEN(message));
    msg = sds_cat(msg, "\r\n");

    int sent = 0;
    for (int i = 0; i < list->count; i++) {
        server_send(srv, list->sockets[i], msg, SDS_LEN(msg));
        sent++;
    }
    sds_free(msg);
    return sent;
}

/* Callback context for listing channels. */
typedef struct {
    sds json;
    int count;
} channel_ctx;

static bool list_channel_cb(const sds key, void *value, void *userdata) {
    subscriber_list *list = (subscriber_list *)value;
    channel_ctx *ctx = (channel_ctx *)userdata;
    if (ctx->count > 0) ctx->json = sds_cat(ctx->json, ",");
    ctx->json = sds_cat(ctx->json, "{\"channel\":\"");
    /* Simple escape — channels are usually simple strings. */
    for (size_t i = 0; i < SDS_LEN(key); i++) {
        char c = key[i];
        if (c == '"' || c == '\\') ctx->json = sds_catlen(ctx->json, "\\", 1);
        ctx->json = sds_catlen(ctx->json, &c, 1);
    }
    ctx->json = sds_catprintf(ctx->json, "\",\"subscribers\":%d}", list->count);
    ctx->count++;
    return true;
}

sds pubsub_list_channels(void) {
    dict *ch = get_channels();
    sds json = sds_cat(sds_empty(), "[");
    channel_ctx ctx = { json, 0 };
    dict_foreach(ch, list_channel_cb, &ctx);
    json = ctx.json;
    json = sds_cat(json, "]");
    return json;
}

int pubsub_channel_count(const sds channel) {
    dict *ch = get_channels();
    subscriber_list *list = (subscriber_list *)dict_get(ch, channel);
    return list ? list->count : 0;
}
