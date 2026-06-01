/*
 * EWLR v6 — O(log n) Insert with Bucket Index
 * =============================================
 * Fixes:
 *   #2  O(n) insert → O(log n) via bucket index
 *   #3  Bucket index implemented (not future work)
 *   #4  DELETE updates heat + entropy cache
 *   #5  Global lock on bucket array split
 *
 * Bucket Index:
 *   Each bucket tracks its MAX value.
 *   On insert, binary search the max-value array
 *   to find target bucket in O(log b) = O(log n/k)
 *   = O(log n) instead of O(n) linear scan.
 *
 * Complexity after fix:
 *   insert : O(log n)  ← was O(n)
 *   search : O(log n)  ← unchanged
 *   delete : O(log n)  ← was O(n), now updates cache
 *   entropy: O(k)=O(1) ← unchanged
 */

#ifndef EWLR_V6_H
#define EWLR_V6_H

#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include <pthread.h>
#include <stdio.h>

#define EWLR_BUCKET_SIZE      20
#define EWLR_MAX_BUCKETS      65536
#define EWLR_ENTROPY_FLOOR    7.5
#define EWLR_WARMUP_QUERIES   200
#define EWLR_DECAY_RATE       0.95
#define EWLR_BASELINE_HEAT    1.0
#define EWLR_ALPHA            0.05
#define EWLR_THRESHOLD_MULT   1.5
#define EWLR_HISTORY_SIZE     100

typedef struct {
    int            *data;
    int             size;
    int             capacity;
    int             sorted;
    int             max_val;      /* NEW: cached max for bucket index */
    double          heat;
    double          last_access;
    double          entropy_cache;
    int             dirty;
    pthread_mutex_t lock;
} BucketV6;

typedef struct {
    BucketV6      **buckets;
    int            *bucket_maxes; /* NEW: bucket index array O(log n) search */
    int             n_buckets;
    int             max_buckets;
    double          threshold;
    double          score_history[EWLR_HISTORY_SIZE];
    int             history_head;
    int             history_size;
    long            total_queries;
    long            total_inserts;
    pthread_rwlock_t index_lock;  /* NEW: reader-writer lock for bucket array */
    /* stats */
    long            restructures_lazy;
    long            restructures_floor;
    long            deletes;
} EWLR6;

EWLR6  *ewlr6_create(void);
void    ewlr6_destroy(EWLR6 *ds);
void    ewlr6_insert(EWLR6 *ds, int value);
int     ewlr6_search(EWLR6 *ds, int value);
int     ewlr6_delete(EWLR6 *ds, int value);
void    ewlr6_print_stats(EWLR6 *ds);

#endif
