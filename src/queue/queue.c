/*
 * queue.c — Job Queue implementation
 *
 * Uses ZelgionDB's KV store to persist queue state.
 * Queue metadata is stored under keys with a special prefix:
 *   __queue:<name>:pending   → list of job_ids
 *   __queue:<name>:processing → list of job_ids
 *   __queue:<name>:failed    → list of job_ids
 *   __queue:<name>:done      → list of job_ids
 *   __job:<id>               → hash with {payload, status, attempts, error}
 */
#include "queue.h"
#include "../sds.h"
#include "../dict.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#ifdef _WIN32
#include <winsock2.h>
#else
#include <sys/time.h>
#endif

/* Generate a unique job ID (timestamp + counter). */
static sds generate_job_id(void) {
    static long long counter = 0;
    counter++;
#ifdef _WIN32
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER ul;
    ul.LowPart = ft.dwLowDateTime;
    ul.HighPart = ft.dwHighDateTime;
    uint64_t ms = (ul.QuadPart / 10000ULL) - 11644473600000ULL;
#else
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    uint64_t ms = (uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000;
#endif
    return sds_catprintf(sds_empty(), "job-%llu-%lld",
                         (unsigned long long)ms, counter);
}

/* Build a key with prefix. Caller frees. */
static sds make_key(const char *prefix, const sds name, const char *suffix) {
    return sds_catprintf(sds_empty(), "%s:%s:%s", prefix, name, suffix);
}

sds queue_enqueue(zelgion_db *db, const sds queue_name, const sds payload) {
    sds job_id = generate_job_id();
    if (!job_id) return NULL;

    /* Store job data as a hash. */
    sds job_key = sds_catprintf(sds_empty(), "__job:%s", job_id);
    db_hset(db, job_key, sds_from("payload"), payload);
    db_hset(db, job_key, sds_from("status"), sds_from("pending"));
    db_hset(db, job_key, sds_from("attempts"), sds_from("0"));

    /* Add job_id to pending list. */
    sds pending_key = make_key("__queue", queue_name, "pending");
    db_lpush(db, pending_key, job_id);

    sds_free(job_key);
    sds_free(pending_key);
    return job_id;
}

sds queue_dequeue(zelgion_db *db, const sds queue_name) {
    /* Pop from the right end of pending (FIFO: LPUSH adds to left, RPOP from right). */
    sds pending_key = make_key("__queue", queue_name, "pending");
    sds job_id = db_rpop(db, pending_key);
    sds_free(pending_key);
    if (!job_id) return NULL;

    /* Update job status to "processing". */
    sds job_key = sds_catprintf(sds_empty(), "__job:%s", job_id);
    db_hset(db, job_key, sds_from("status"), sds_from("processing"));

    /* Add to processing list. */
    sds proc_key = make_key("__queue", queue_name, "processing");
    db_lpush(db, proc_key, job_id);
    sds_free(proc_key);

    /* Get payload to return to worker. */
    sds payload = db_hget(db, job_key, sds_from("payload"));
    sds_free(job_key);

    /* Return payload + job_id encoded as "job_id|payload". */
    sds result = sds_catprintf(sds_empty(), "%s|%s", job_id, payload ? payload : (sds)"");
    sds_free(job_id);
    if (payload) sds_free(payload);
    return result;
}

bool queue_ack(zelgion_db *db, const sds queue_name, const sds job_id) {
    sds job_key = sds_catprintf(sds_empty(), "__job:%s", job_id);
    /* Update status to "done". */
    db_hset(db, job_key, sds_from("status"), sds_from("done"));
    sds_free(job_key);
    /* Note: we don't remove from processing list for simplicity.
     * A production version would track position. */
    return true;
}

bool queue_fail(zelgion_db *db, const sds queue_name, const sds job_id) {
    sds job_key = sds_catprintf(sds_empty(), "__job:%s", job_id);

    /* Increment attempts. */
    sds attempts_str = db_hget(db, job_key, sds_from("attempts"));
    long long attempts = attempts_str ? strtoll(attempts_str, NULL, 10) : 0;
    attempts++;
    sds new_attempts = sds_from_longlong(attempts);
    db_hset(db, job_key, sds_from("attempts"), new_attempts);
    sds_free(new_attempts);
    if (attempts_str) sds_free(attempts_str);

    /* Check retry limit (max 3). */
    if (attempts < 3) {
        /* Re-queue to pending. */
        db_hset(db, job_key, sds_from("status"), sds_from("pending"));
        sds pending_key = make_key("__queue", queue_name, "pending");
        db_lpush(db, pending_key, job_id);
        sds_free(pending_key);
    } else {
        /* Move to failed. */
        db_hset(db, job_key, sds_from("status"), sds_from("failed"));
        sds failed_key = make_key("__queue", queue_name, "failed");
        db_lpush(db, failed_key, job_id);
        sds_free(failed_key);
    }
    sds_free(job_key);
    return true;
}
