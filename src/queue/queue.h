/*
 * queue.h — Job Queue for ZelgionDB
 *
 * FIFO queue with job tracking (pending/processing/failed/done).
 * Supports retry with max attempts.
 */
#ifndef ZELGION_QUEUE_H
#define ZELGION_QUEUE_H

#include "../sds.h"
#include "../db.h"

/* Enqueue a job. Returns job_id (sds, caller must free) or NULL on failure. */
sds queue_enqueue(zelgion_db *db, const sds queue_name, const sds payload);

/* Dequeue the next pending job. Returns job payload (sds) or NULL if empty.
 * The job transitions to "processing" state. */
sds queue_dequeue(zelgion_db *db, const sds queue_name);

/* Mark a job as successfully completed. Returns true if job was found. */
bool queue_ack(zelgion_db *db, const sds queue_name, const sds job_id);

/* Mark a job as failed. If retries remain, re-queue. Returns true if found. */
bool queue_fail(zelgion_db *db, const sds queue_name, const sds job_id);

#endif /* ZELGION_QUEUE_H */
