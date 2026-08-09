/*
 * dict.c — Hash table implementation
 */
#include "dict.h"

#include <stdlib.h>
#include <string.h>

uint64_t dict_hash(const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    uint64_t h = 1469598103934665603ULL; /* FNV offset basis */
    for (size_t i = 0; i < len; i++) {
        h ^= p[i];
        h *= 1099511628211ULL; /* FNV prime */
    }
    return h;
}

static size_t next_pow2(size_t v) {
    if (v < 8) return 8;
    size_t c = 8;
    while (c < v) c <<= 1;
    return c;
}

dict *dict_create(size_t initial_cap, dict_free_fn free_fn) {
    dict *d = (dict *)malloc(sizeof(dict));
    if (!d) return NULL;
    d->cap = next_pow2(initial_cap);
    d->count = 0;
    d->used = 0;
    d->free_value = free_fn;
    d->slots = (dict_entry *)calloc(d->cap, sizeof(dict_entry));
    if (!d->slots) { free(d); return NULL; }
    return d;
}

void dict_destroy(dict *d) {
    if (!d) return;
    for (size_t i = 0; i < d->cap; i++) {
        if (d->slots[i].flags == DICT_SLOT_USED) {
            sds_free(d->slots[i].key);
            if (d->free_value && d->slots[i].value)
                d->free_value(d->slots[i].value);
        }
    }
    free(d->slots);
    free(d);
}

static size_t dict_probe(const dict *d, const sds key, size_t *first_deleted) {
    if (first_deleted) *first_deleted = SIZE_MAX;
    size_t mask = d->cap - 1;
    size_t idx = (size_t)(dict_hash(key, SDS_LEN(key)) & mask);
    for (size_t i = 0; i < d->cap; i++) {
        size_t slot = (idx + i) & mask;
        if (d->slots[slot].flags == DICT_SLOT_EMPTY) {
            return slot; /* not found — return empty slot for insertion */
        }
        if (d->slots[slot].flags == DICT_SLOT_DELETED) {
            if (first_deleted && *first_deleted == SIZE_MAX)
                *first_deleted = slot;
            continue;
        }
        /* USED: check key match */
        if (SDS_LEN(d->slots[slot].key) == SDS_LEN(key) &&
            memcmp(d->slots[slot].key, key, SDS_LEN(key)) == 0) {
            return slot; /* found */
        }
    }
    return SIZE_MAX; /* table full (shouldn't happen — we resize) */
}

static bool dict_resize(dict *d, size_t newcap) {
    newcap = next_pow2(newcap);
    dict_entry *old = d->slots;
    size_t oldcap = d->cap;
    dict_entry *fresh = (dict_entry *)calloc(newcap, sizeof(dict_entry));
    if (!fresh) return false;
    d->slots = fresh;
    d->cap = newcap;
    d->count = 0;
    d->used = 0;
    /* Reinsert all USED entries. */
    for (size_t i = 0; i < oldcap; i++) {
        if (old[i].flags == DICT_SLOT_USED) {
            dict_set(d, old[i].key, old[i].value);
            /* dict_set will dup the key, so free the old one. */
            sds_free(old[i].key);
        }
    }
    free(old);
    return true;
}

bool dict_set(dict *d, const sds key, void *value) {
    /* Resize if load factor > 0.75 */
    if ((d->used + 1) * 4 >= d->cap * 3) {
        if (!dict_resize(d, d->cap * 2)) return false;
    }
    size_t first_del;
    size_t slot = dict_probe(d, key, &first_del);
    if (slot == SIZE_MAX) return false;
    /* If not found but we saw a deleted slot, use it. */
    bool is_new = (d->slots[slot].flags != DICT_SLOT_USED);
    if (is_new && first_del != SIZE_MAX) slot = first_del;

    if (d->slots[slot].flags == DICT_SLOT_USED) {
        /* Overwrite existing — free old value. */
        if (d->free_value && d->slots[slot].value)
            d->free_value(d->slots[slot].value);
        d->slots[slot].value = value;
    } else {
        /* Insert new. */
        if (d->slots[slot].flags != DICT_SLOT_DELETED) d->used++;
        d->slots[slot].key = sds_dup(key);
        d->slots[slot].value = value;
        d->slots[slot].flags = DICT_SLOT_USED;
        d->count++;
    }
    return true;
}

void *dict_get(const dict *d, const sds key) {
    size_t slot = dict_probe(d, key, NULL);
    if (slot == SIZE_MAX) return NULL;
    if (d->slots[slot].flags != DICT_SLOT_USED) return NULL;
    return d->slots[slot].value;
}

bool dict_del(dict *d, const sds key) {
    size_t slot = dict_probe(d, key, NULL);
    if (slot == SIZE_MAX) return false;
    if (d->slots[slot].flags != DICT_SLOT_USED) return false;
    sds_free(d->slots[slot].key);
    if (d->free_value && d->slots[slot].value)
        d->free_value(d->slots[slot].value);
    d->slots[slot].key = NULL;
    d->slots[slot].value = NULL;
    d->slots[slot].flags = DICT_SLOT_DELETED;
    d->count--;
    /* Shrink if too sparse (< 10% used). */
    if (d->cap > 16 && d->count * 10 < d->cap) {
        dict_resize(d, d->cap / 2);
    }
    return true;
}

bool dict_has(const dict *d, const sds key) {
    size_t slot = dict_probe(d, key, NULL);
    if (slot == SIZE_MAX) return false;
    return d->slots[slot].flags == DICT_SLOT_USED;
}

void dict_foreach(const dict *d, dict_iter_fn fn, void *userdata) {
    for (size_t i = 0; i < d->cap; i++) {
        if (d->slots[i].flags == DICT_SLOT_USED) {
            if (!fn(d->slots[i].key, d->slots[i].value, userdata))
                return;
        }
    }
}

size_t dict_size(const dict *d) { return d->count; }
size_t dict_cap(const dict *d) { return d->cap; }
