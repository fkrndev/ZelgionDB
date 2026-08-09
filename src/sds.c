/*
 * sds.c — Simple Dynamic Strings implementation
 */
#include "sds.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>

/* Round capacity up to a growth-friendly size (next power of two-ish). */
static size_t sds_round_cap(size_t needed) {
    if (needed < 16) return 16;
    size_t c = 16;
    while (c < needed) c <<= 1;
    return c;
}

/* Allocate a fresh sds with given capacity. */
static sds sds_alloc(size_t cap) {
    size_t total = sizeof(sds_hdr) + cap + 1;
    sds_hdr *h = (sds_hdr *)malloc(total);
    if (!h) return NULL;
    h->len = 0;
    h->cap = (uint32_t)cap;
    char *s = (char *)h + sizeof(sds_hdr);
    s[0] = '\0';
    return s;
}

sds sds_empty(void) {
    return sds_alloc(0);
}

sds sds_new(const void *init, size_t len) {
    sds s = sds_alloc(sds_round_cap(len));
    if (!s) return NULL;
    if (len && init) memcpy(s, init, len);
    s[len] = '\0';
    SDS_LEN(s) = (uint32_t)len;
    return s;
}

sds sds_from(const char *str) {
    if (!str) return sds_empty();
    return sds_new(str, strlen(str));
}

sds sds_dup(const sds s) {
    return sds_new(s, SDS_LEN(s));
}

void sds_free(sds s) {
    if (s) free(SDS_HDR(s));
}

/* Ensure at least `addlen` bytes are available; may realloc. */
static sds sds_make_room(sds s, size_t addlen) {
    if (SDS_AVAIL(s) >= addlen) return s;
    size_t newlen = SDS_LEN(s) + addlen;
    size_t newcap = sds_round_cap(newlen);
    size_t total = sizeof(sds_hdr) + newcap + 1;
    sds_hdr *h = (sds_hdr *)realloc(SDS_HDR(s), total);
    if (!h) return NULL;
    h->cap = (uint32_t)newcap;
    return (char *)h + sizeof(sds_hdr);
}

sds sds_catlen(sds s, const void *t, size_t len) {
    s = sds_make_room(s, len);
    if (!s) return NULL;
    memcpy(s + SDS_LEN(s), t, len);
    SDS_LEN(s) += (uint32_t)len;
    s[SDS_LEN(s)] = '\0';
    return s;
}

sds sds_catsds(sds s, const sds t) {
    return sds_catlen(s, t, SDS_LEN(t));
}

sds sds_cat(sds s, const char *t) {
    if (!t) return s;
    return sds_catlen(s, t, strlen(t));
}

sds sds_cpylen(sds s, const void *t, size_t len) {
    s = sds_make_room(s, len > SDS_LEN(s) ? len - SDS_LEN(s) : 0);
    if (!s) return NULL;
    memcpy(s, t, len);
    SDS_LEN(s) = (uint32_t)len;
    s[len] = '\0';
    return s;
}

sds sds_cpy(sds s, const char *t) {
    if (!t) return s;
    return sds_cpylen(s, t, strlen(t));
}

sds sds_range(sds s, ssize_t start, ssize_t end) {
    size_t len = SDS_LEN(s);
    if (len == 0) return s;
    if (start < 0) start += (ssize_t)len;
    if (end < 0)   end   += (ssize_t)len;
    if (start < 0) start = 0;
    if (end < 0)   end = 0;
    if ((size_t)start > len) start = (ssize_t)len;
    if ((size_t)end >= len)  end = (ssize_t)len - 1;
    if (start > end) {
        SDS_LEN(s) = 0;
        s[0] = '\0';
        return s;
    }
    size_t newlen = (size_t)end - (size_t)start + 1;
    if (start > 0) memmove(s, s + start, newlen);
    SDS_LEN(s) = (uint32_t)newlen;
    s[newlen] = '\0';
    return s;
}

void sds_clear(sds s) {
    SDS_LEN(s) = 0;
    s[0] = '\0';
}

int sds_cmp(const sds a, const sds b) {
    size_t la = SDS_LEN(a), lb = SDS_LEN(b);
    size_t minlen = la < lb ? la : lb;
    int c = memcmp(a, b, minlen);
    if (c != 0) return c;
    if (la < lb) return -1;
    if (la > lb) return 1;
    return 0;
}

sds sds_catprintf(sds s, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    /* First try with a small stack buffer. */
    char buf[256];
    va_list ap2;
    va_copy(ap2, ap);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap2);
    va_end(ap2);
    if (n < 0) { va_end(ap); return s; }
    if ((size_t)n < sizeof(buf)) {
        s = sds_catlen(s, buf, (size_t)n);
    } else {
        /* Need a bigger buffer. */
        size_t need = (size_t)n + 1;
        char *dyn = (char *)malloc(need);
        if (dyn) {
            vsnprintf(dyn, need, fmt, ap);
            s = sds_catlen(s, dyn, (size_t)n);
            free(dyn);
        }
    }
    va_end(ap);
    return s;
}

sds sds_from_longlong(long long v) {
    char buf[32];
    int n = snprintf(buf, sizeof(buf), "%lld", v);
    return sds_new(buf, (size_t)n);
}
