/*
 * dict.h — Hash table for ZelgionDB
 *
 * Open addressing with linear probing. Keys are SDS strings.
 * Values are void* (caller owns memory management of values).
 *
 * The dict automatically resizes when load factor exceeds 0.75.
 */
#ifndef ZELGION_DICT_H
#define ZELGION_DICT_H

#include "sds.h"
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    sds     key;        /* NULL if slot is empty */
    void   *value;      /* opaque pointer owned by caller */
    uint8_t flags;      /* slot state flags */
} dict_entry;

#define DICT_SLOT_EMPTY   0
#define DICT_SLOT_USED    1
#define DICT_SLOT_DELETED 2

typedef void (*dict_free_fn)(void *value);

typedef struct {
    dict_entry    *slots;
    size_t         cap;          /* power-of-two */
    size_t         count;        /* active entries */
    size_t         used;         /* used + deleted slots */
    dict_free_fn   free_value;   /* called on overwrite / destroy */
} dict;

/* Create / destroy */
dict *dict_create(size_t initial_cap, dict_free_fn free_fn);
void  dict_destroy(dict *d);

/* Basic ops — return true on success */
bool  dict_set(dict *d, const sds key, void *value);   /* insert or update */
void *dict_get(const dict *d, const sds key);           /* NULL if missing */
bool  dict_del(dict *d, const sds key);                 /* true if found & removed */
bool  dict_has(const dict *d, const sds key);

/* Iteration */
typedef bool (*dict_iter_fn)(const sds key, void *value, void *userdata);
void  dict_foreach(const dict *d, dict_iter_fn fn, void *userdata);

/* Stats */
size_t dict_size(const dict *d);
size_t dict_cap(const dict *d);

/* Helper: hash function (FNV-1a) */
uint64_t dict_hash(const void *data, size_t len);

#endif /* ZELGION_DICT_H */
