/*
 * EWLR — Entropy-Weighted Lazy Restructuring
 * Production C Implementation
 * ==========================================
 * Authors: Aniruddha Tayade + Claude
 *
 * Complete data structure with:
 *   - INSERT, SEARCH, DELETE
 *   - O(log k) binary search per bucket
 *   - O(n) entropy with cache
 *   - Exponential heat decay
 *   - Auto-tuned threshold (EMA)
 *   - Hard floor entropy guarantee
 *   - Thread-safe (per-bucket mutex)
 */

#ifndef EWLR_H
#define EWLR_H

#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include <pthread.h>
#include <stdio.h>

/* ── Constants ─────────────────────────────────────── */
#define EWLR_BUCKET_SIZE      20
#define EWLR_MAX_BUCKETS      65536
#define EWLR_ENTROPY_FLOOR    7.5
#define EWLR_WARMUP_QUERIES   200
#define EWLR_DECAY_RATE       0.95
#define EWLR_BASELINE_HEAT    1.0
#define EWLR_ALPHA            0.05
#define EWLR_THRESHOLD_MULT   1.5
#define EWLR_HISTORY_SIZE     100

/* ── Bucket ─────────────────────────────────────────── */
typedef struct {
    int            *data;
    int             size;
    int             capacity;
    int             sorted;         /* 1 if sorted, 0 if not   */
    double          heat;
    double          last_access;    /* unix timestamp           */
    double          entropy_cache;
    int             dirty;          /* 1 = recompute entropy    */
    pthread_mutex_t lock;
} Bucket;

/* ── EWLR ───────────────────────────────────────────── */
typedef struct {
    Bucket        **buckets;
    int             n_buckets;
    int             max_buckets;
    double          threshold;
    double          score_history[EWLR_HISTORY_SIZE];
    int             history_head;
    int             history_size;
    long            total_queries;
    long            total_inserts;
    /* stats */
    long            restructures_lazy;
    long            restructures_floor;
    long            restructures_delete;
} EWLR;

/* ── Public API ─────────────────────────────────────── */
EWLR   *ewlr_create(void);
void    ewlr_destroy(EWLR *ds);
void    ewlr_insert(EWLR *ds, int value);
int     ewlr_search(EWLR *ds, int value);
int     ewlr_delete(EWLR *ds, int value);
void    ewlr_print_stats(EWLR *ds);

#endif /* EWLR_H */
