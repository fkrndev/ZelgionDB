/*
 * resp.h — RESP (REdis Serialization Protocol) parser for ZelgionDB
 *
 * RESP is the wire protocol Redis uses. Supporting it means any
 * Redis client (redis-cli, ioredis, phpredis, etc.) can connect to
 * ZelgionDB without modification.
 *
 * Protocol summary:
 *   Simple String:  +OK\r\n
 *   Error:          -ERR message\r\n
 *   Integer:        :123\r\n
 *   Bulk String:    $5\r\nhello\r\n      ($-1\r\n = nil)
 *   Array:          *2\r\n$3\r\nfoo\r\n$3\r\nbar\r\n
 */
#ifndef ZELGION_RESP_H
#define ZELGION_RESP_H

#include "sds.h"
#include <stdbool.h>
#include <stddef.h>

/* RESP value types */
typedef enum {
    RESP_NIL = 0,
    RESP_STRING,    /* simple string (+) */
    RESP_ERROR,     /* error (-)          */
    RESP_INTEGER,   /* integer  (:)       */
    RESP_BULK,      /* bulk string ($)    */
    RESP_ARRAY,     /* array (*)          */
} resp_type;

typedef struct resp_value {
    resp_type type;
    /* For STRING / ERROR / BULK: data holds the string. */
    sds data;
    /* For INTEGER: holds the value. */
    long long integer;
    /* For ARRAY: holds child elements. */
    struct resp_value **elements;
    size_t count;
} resp_value;

/* Parse a RESP value from a buffer.
 * Returns number of bytes consumed, or 0 if incomplete, or -1 on error.
 * On success, *out is set to a newly allocated resp_value (caller must free).
 */
int resp_parse(const char *buf, size_t len, resp_value **out);

/* Free a resp_value tree. */
void resp_free(resp_value *v);

/* Builders — write RESP-encoded data into an sds buffer. */
sds resp_write_string(sds out, const char *str);
sds resp_write_error(sds out, const char *msg);
sds resp_write_integer(sds out, long long v);
sds resp_write_bulk(sds out, const void *data, size_t len);
sds resp_write_nil(sds out);
sds resp_write_array_header(sds out, size_t count);

#endif /* ZELGION_RESP_H */
