/*
 * sds.h — Simple Dynamic Strings for ZelgionDB
 *
 * A Redis-style string library: length-prefixed, binary-safe, heap-allocated.
 * The SDS header sits *before* the pointer returned to the caller, so the
 * returned pointer can be used as a normal `char *` while still carrying
 * length and capacity metadata.
 */
#ifndef ZELGION_SDS_H
#define ZELGION_SDS_H

#include <stddef.h>
#include <stdint.h>

#ifdef _WIN32
#include <basetsd.h>
typedef SSIZE_T ssize_t;
#else
#include <sys/types.h>
#endif

typedef char *sds;

/* SDS header (laid out before the visible char*). */
typedef struct {
    uint32_t len;       /* current string length (excluding nul) */
    uint32_t cap;       /* allocated capacity (excluding nul)    */
    /* followed by `cap + 1` bytes of buffer (last byte is '\0') */
} sds_hdr;

#define SDS_HDR(s)   ((sds_hdr *)((s) - sizeof(sds_hdr)))
#define SDS_LEN(s)   (SDS_HDR(s)->len)
#define SDS_CAP(s)   (SDS_HDR(s)->cap)
#define SDS_AVAIL(s) (SDS_CAP(s) - SDS_LEN(s))

/* Create / free */
sds  sds_new(const void *init, size_t len);
sds  sds_from(const char *str);           /* from C-string */
sds  sds_empty(void);
sds  sds_dup(const sds s);                /* deep copy */
void sds_free(sds s);

/* Mutate (return new pointer — may realloc) */
sds  sds_catlen(sds s, const void *t, size_t len);
sds  sds_catsds(sds s, const sds t);
sds  sds_cat(sds s, const char *t);
sds  sds_cpylen(sds s, const void *t, size_t len);
sds  sds_cpy(sds s, const char *t);

/* Trim / range */
sds  sds_range(sds s, ssize_t start, ssize_t end);
void sds_clear(sds s);                    /* set len=0, keep cap */

/* Compare */
int  sds_cmp(const sds a, const sds b);

/* Format (printf-style) */
sds  sds_catprintf(sds s, const char *fmt, ...);

/* Integer helpers */
sds  sds_from_longlong(long long v);

#endif /* ZELGION_SDS_H */
