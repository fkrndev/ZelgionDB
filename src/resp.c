/*
 * resp.c — RESP protocol parser implementation
 */
#include "resp.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>

static resp_value *resp_new(resp_type t) {
    resp_value *v = (resp_value *)calloc(1, sizeof(resp_value));
    if (!v) return NULL;
    v->type = t;
    return v;
}

void resp_free(resp_value *v) {
    if (!v) return;
    if (v->data) sds_free(v->data);
    if (v->elements) {
        for (size_t i = 0; i < v->count; i++)
            resp_free(v->elements[i]);
        free(v->elements);
    }
    free(v);
}

/* Find \r\n in buf starting at offset. Returns index of \r or SIZE_MAX. */
static size_t find_crlf(const char *buf, size_t start, size_t len) {
    for (size_t i = start; i + 1 < len; i++) {
        if (buf[i] == '\r' && buf[i + 1] == '\n') return i;
    }
    return SIZE_MAX;
}

/* Parse one RESP value starting at buf[0]. Returns bytes consumed or 0/-1. */
static int resp_parse_one(const char *buf, size_t len, resp_value **out) {
    if (len == 0) return 0;
    char type = buf[0];

    /* Simple string, error, integer — all single line. */
    if (type == '+' || type == '-' || type == ':') {
        size_t eol = find_crlf(buf, 1, len);
        if (eol == SIZE_MAX) return 0; /* incomplete */
        size_t slen = eol - 1;
        resp_value *v = resp_new(type == '+' ? RESP_STRING
                              : type == '-' ? RESP_ERROR : RESP_INTEGER);
        if (!v) return -1;
        if (type == ':') {
            /* Parse integer. */
            char tmp[32];
            if (slen >= sizeof(tmp)) return -1;
            memcpy(tmp, buf + 1, slen);
            tmp[slen] = '\0';
            v->integer = strtoll(tmp, NULL, 10);
        } else {
            v->data = sds_new(buf + 1, slen);
        }
        *out = v;
        return (int)(eol + 2);
    }

    /* Bulk string: $<len>\r\n<data>\r\n */
    if (type == '$') {
        size_t eol = find_crlf(buf, 1, len);
        if (eol == SIZE_MAX) return 0;
        char tmp[32];
        size_t slen = eol - 1;
        if (slen >= sizeof(tmp)) return -1;
        memcpy(tmp, buf + 1, slen);
        tmp[slen] = '\0';
        long long blen = strtoll(tmp, NULL, 10);
        if (blen < 0) {
            /* $-1\r\n = nil bulk */
            resp_value *v = resp_new(RESP_NIL);
            *out = v;
            return (int)(eol + 2);
        }
        size_t need = eol + 2 + (size_t)blen + 2;
        if (len < need) return 0; /* incomplete */
        resp_value *v = resp_new(RESP_BULK);
        v->data = sds_new(buf + eol + 2, (size_t)blen);
        *out = v;
        return (int)need;
    }

    /* Array: *<count>\r\n<elements...> */
    if (type == '*') {
        size_t eol = find_crlf(buf, 1, len);
        if (eol == SIZE_MAX) return 0;
        char tmp[32];
        size_t slen = eol - 1;
        if (slen >= sizeof(tmp)) return -1;
        memcpy(tmp, buf + 1, slen);
        tmp[slen] = '\0';
        long long count = strtoll(tmp, NULL, 10);
        if (count < 0) {
            resp_value *v = resp_new(RESP_NIL);
            *out = v;
            return (int)(eol + 2);
        }
        resp_value *v = resp_new(RESP_ARRAY);
        v->count = (size_t)count;
        v->elements = (resp_value **)calloc((size_t)count, sizeof(resp_value *));
        if (!v->elements && count > 0) { resp_free(v); return -1; }
        size_t pos = eol + 2;
        for (size_t i = 0; i < (size_t)count; i++) {
            resp_value *child = NULL;
            int consumed = resp_parse_one(buf + pos, len - pos, &child);
            if (consumed <= 0) { resp_free(v); return consumed; }
            v->elements[i] = child;
            pos += (size_t)consumed;
        }
        *out = v;
        return (int)pos;
    }

    /* Unknown type. */
    return -1;
}

int resp_parse(const char *buf, size_t len, resp_value **out) {
    *out = NULL;
    return resp_parse_one(buf, len, out);
}

/* --- Builders --- */

sds resp_write_string(sds out, const char *str) {
    out = sds_cat(out, "+");
    out = sds_cat(out, str);
    out = sds_cat(out, "\r\n");
    return out;
}

sds resp_write_error(sds out, const char *msg) {
    out = sds_cat(out, "-ERR ");
    out = sds_cat(out, msg);
    out = sds_cat(out, "\r\n");
    return out;
}

sds resp_write_integer(sds out, long long v) {
    out = sds_cat(out, ":");
    sds num = sds_from_longlong(v);
    out = sds_catsds(out, num);
    sds_free(num);
    out = sds_cat(out, "\r\n");
    return out;
}

sds resp_write_bulk(sds out, const void *data, size_t len) {
    sds hdr = sds_catprintf(sds_empty(), "$%zu\r\n", len);
    out = sds_catsds(out, hdr);
    sds_free(hdr);
    out = sds_catlen(out, data, len);
    out = sds_cat(out, "\r\n");
    return out;
}

sds resp_write_nil(sds out) {
    return sds_cat(out, "$-1\r\n");
}

sds resp_write_array_header(sds out, size_t count) {
    return sds_catprintf(out, "*%zu\r\n", count);
}
