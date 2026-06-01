/*
 * EWLR — C Implementation
 * Full production-grade with INSERT, SEARCH, DELETE
 */

#include "ewlr.h"
#include <assert.h>

/* ── Time helper ────────────────────────────────────── */
static double now_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec * 1e-9;
}

/* ── Bucket helpers ─────────────────────────────────── */
static Bucket *bucket_create(void) {
    Bucket *b    = calloc(1, sizeof(Bucket));
    b->capacity  = EWLR_BUCKET_SIZE * 2;
    b->data      = malloc(b->capacity * sizeof(int));
    b->size      = 0;
    b->sorted    = 1;
    b->heat      = EWLR_BASELINE_HEAT;
    b->last_access = now_sec();
    b->entropy_cache = 0.0;
    b->dirty     = 1;
    pthread_mutex_init(&b->lock, NULL);
    return b;
}

static void bucket_destroy(Bucket *b) {
    if (!b) return;
    free(b->data);
    pthread_mutex_destroy(&b->lock);
    free(b);
}

static void bucket_grow(Bucket *b) {
    b->capacity *= 2;
    b->data      = realloc(b->data, b->capacity * sizeof(int));
}

/* Binary search: returns index where value should be */
static int bucket_bisect(Bucket *b, int value) {
    int lo = 0, hi = b->size;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (b->data[mid] < value) lo = mid + 1;
        else                       hi = mid;
    }
    return lo;
}

static void bucket_sort(Bucket *b) {
    /* insertion sort — fast for small k */
    for (int i = 1; i < b->size; i++) {
        int key = b->data[i], j = i - 1;
        while (j >= 0 && b->data[j] > key) {
            b->data[j+1] = b->data[j];
            j--;
        }
        b->data[j+1] = key;
    }
    b->sorted = 1;
    b->dirty  = 1;
}

/* ── Entropy — O(k) ─────────────────────────────────── */
static double bucket_entropy(Bucket *b) {
    if (!b->dirty) return b->entropy_cache;
    if (b->size <= 1) { b->entropy_cache = 0.0; b->dirty = 0; return 0.0; }

    int n = b->size;

    /* adjacent disorder */
    int adj = 0;
    for (int i = 0; i < n-1; i++)
        if (b->data[i] > b->data[i+1]) adj++;
    double adj_score = (double)adj / (n - 1);

    /* variance of differences */
    double sum_d = 0.0;
    for (int i = 0; i < n-1; i++)
        sum_d += abs(b->data[i+1] - b->data[i]);
    double mean_d = sum_d / (n - 1);
    double var = 0.0;
    for (int i = 0; i < n-1; i++) {
        double diff = abs(b->data[i+1] - b->data[i]) - mean_d;
        var += diff * diff;
    }
    var /= (n - 1);

    int rng = b->data[0], rng_max = b->data[0];
    for (int i = 1; i < n; i++) {
        if (b->data[i] < rng)     rng     = b->data[i];
        if (b->data[i] > rng_max) rng_max = b->data[i];
    }
    double range = rng_max - rng;
    double var_score = (range > 0) ? fmin(var / (range*range), 1.0) : 0.0;

    double score = (0.7*adj_score + 0.3*var_score) * 10.0;
    b->entropy_cache = score;
    b->dirty         = 0;
    return score;
}

/* ── Threshold auto-tune ────────────────────────────── */
static void ewlr_tune_threshold(EWLR *ds, double score) {
    ds->score_history[ds->history_head % EWLR_HISTORY_SIZE] = score;
    ds->history_head++;
    if (ds->history_size < EWLR_HISTORY_SIZE) ds->history_size++;

    if (ds->history_size >= 10) {
        double sum = 0.0;
        int    cnt = ds->history_size;
        for (int i = 0; i < cnt; i++)
            sum += ds->score_history[i];
        double mu     = sum / cnt;
        double target = mu * EWLR_THRESHOLD_MULT;
        ds->threshold = (1.0 - EWLR_ALPHA) * ds->threshold
                      + EWLR_ALPHA * target;
    }
}

/* ── Decayed heat ───────────────────────────────────── */
static double decayed_heat(Bucket *b) {
    double elapsed = now_sec() - b->last_access;
    return b->heat * pow(EWLR_DECAY_RATE, elapsed);
}

/* ── EWLR create/destroy ────────────────────────────── */
EWLR *ewlr_create(void) {
    EWLR *ds       = calloc(1, sizeof(EWLR));
    ds->max_buckets = EWLR_MAX_BUCKETS;
    ds->buckets    = calloc(ds->max_buckets, sizeof(Bucket*));
    ds->buckets[0] = bucket_create();
    ds->n_buckets  = 1;
    ds->threshold  = 5.0;
    return ds;
}

void ewlr_destroy(EWLR *ds) {
    for (int i = 0; i < ds->n_buckets; i++)
        bucket_destroy(ds->buckets[i]);
    free(ds->buckets);
    free(ds);
}

/* ── INSERT ─────────────────────────────────────────── */
void ewlr_insert(EWLR *ds, int value) {
    ds->total_inserts++;

    /* find target bucket */
    int target = ds->n_buckets - 1;
    for (int i = 0; i < ds->n_buckets; i++) {
        Bucket *b = ds->buckets[i];
        if (b->size == 0 || value <= b->data[b->size-1]) {
            target = i;
            break;
        }
    }

    Bucket *b = ds->buckets[target];
    pthread_mutex_lock(&b->lock);

    if (b->size >= b->capacity) bucket_grow(b);

    if (b->sorted) {
        /* binary insert — O(log k) compare, O(k) shift */
        int pos = bucket_bisect(b, value);
        memmove(&b->data[pos+1], &b->data[pos],
                (b->size - pos) * sizeof(int));
        b->data[pos] = value;
    } else {
        b->data[b->size] = value;
    }
    b->size++;
    b->dirty = 1;

    /* split if oversized */
    if (b->size > EWLR_BUCKET_SIZE * 2 &&
        ds->n_buckets < ds->max_buckets) {
        int mid      = b->size / 2;
        Bucket *nb   = bucket_create();
        nb->size     = b->size - mid;
        nb->sorted   = b->sorted;
        memcpy(nb->data, &b->data[mid], nb->size * sizeof(int));
        b->size      = mid;
        b->dirty = nb->dirty = 1;

        /* insert new bucket after current */
        memmove(&ds->buckets[target+2], &ds->buckets[target+1],
                (ds->n_buckets - target - 1) * sizeof(Bucket*));
        ds->buckets[target+1] = nb;
        ds->n_buckets++;
    }

    pthread_mutex_unlock(&b->lock);
}

/* ── SEARCH ─────────────────────────────────────────── */
int ewlr_search(EWLR *ds, int value) {
    ds->total_queries++;
    double t = now_sec();

    for (int i = 0; i < ds->n_buckets; i++) {
        Bucket *b = ds->buckets[i];
        pthread_mutex_lock(&b->lock);

        int found = 0;
        if (b->sorted) {
            int pos = bucket_bisect(b, value);
            found = (pos < b->size && b->data[pos] == value);
        } else {
            for (int j = 0; j < b->size; j++)
                if (b->data[j] == value) { found = 1; break; }
        }

        if (!found) { pthread_mutex_unlock(&b->lock); continue; }

        /* update heat */
        b->heat        = decayed_heat(b) + 1.0;
        b->last_access = t;

        double e     = bucket_entropy(b);
        double score = b->heat * e;
        ewlr_tune_threshold(ds, score);

        /* dual-mode restructure decision */
        if (e > EWLR_ENTROPY_FLOOR) {
            bucket_sort(b);
            b->heat *= 0.3;
            ds->restructures_floor++;
        } else if (ds->total_queries >= EWLR_WARMUP_QUERIES
                   && score > ds->threshold) {
            bucket_sort(b);
            b->heat *= 0.3;
            ds->restructures_lazy++;
        }

        pthread_mutex_unlock(&b->lock);
        return 1;
    }
    return 0;
}

/* ── DELETE ─────────────────────────────────────────── */
int ewlr_delete(EWLR *ds, int value) {
    for (int i = 0; i < ds->n_buckets; i++) {
        Bucket *b = ds->buckets[i];
        pthread_mutex_lock(&b->lock);

        int pos = -1;
        if (b->sorted) {
            int idx = bucket_bisect(b, value);
            if (idx < b->size && b->data[idx] == value)
                pos = idx;
        } else {
            for (int j = 0; j < b->size; j++)
                if (b->data[j] == value) { pos = j; break; }
        }

        if (pos == -1) { pthread_mutex_unlock(&b->lock); continue; }

        /* shift left — O(k) */
        memmove(&b->data[pos], &b->data[pos+1],
                (b->size - pos - 1) * sizeof(int));
        b->size--;
        b->dirty = 1;

        pthread_mutex_unlock(&b->lock);
        ds->restructures_delete++;
        return 1;
    }
    return 0;
}

/* ── Stats ──────────────────────────────────────────── */
void ewlr_print_stats(EWLR *ds) {
    long total_r = ds->restructures_lazy
                 + ds->restructures_floor
                 + ds->restructures_delete;
    printf("  Buckets          : %d\n",  ds->n_buckets);
    printf("  Total inserts    : %ld\n", ds->total_inserts);
    printf("  Total queries    : %ld\n", ds->total_queries);
    printf("  Restructures     : %ld\n", total_r);
    printf("    lazy           : %ld\n", ds->restructures_lazy);
    printf("    hard floor     : %ld\n", ds->restructures_floor);
    printf("    delete         : %ld\n", ds->restructures_delete);
    printf("  Threshold        : %.4f\n", ds->threshold);
}
