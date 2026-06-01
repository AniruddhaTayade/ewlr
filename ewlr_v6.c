/*
 * EWLR v6 — O(log n) Implementation
 */

#include "ewlr_v6.h"
#include <assert.h>

/* ── Time ───────────────────────────────────────────── */
static double now_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec * 1e-9;
}

/* ── Bucket ─────────────────────────────────────────── */
static BucketV6 *bucket_create(void) {
    BucketV6 *b  = calloc(1, sizeof(BucketV6));
    b->capacity  = EWLR_BUCKET_SIZE * 2;
    b->data      = malloc(b->capacity * sizeof(int));
    b->size      = 0;
    b->sorted    = 1;
    b->max_val   = 0x7fffffff;   /* INT_MAX sentinel */
    b->heat      = EWLR_BASELINE_HEAT;
    b->last_access = now_sec();
    b->dirty     = 1;
    pthread_mutex_init(&b->lock, NULL);
    return b;
}

static void bucket_destroy(BucketV6 *b) {
    if (!b) return;
    free(b->data);
    pthread_mutex_destroy(&b->lock);
    free(b);
}

static void bucket_grow(BucketV6 *b) {
    b->capacity *= 2;
    b->data = realloc(b->data, b->capacity * sizeof(int));
}

static int bucket_bisect(BucketV6 *b, int value) {
    int lo = 0, hi = b->size;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (b->data[mid] < value) lo = mid + 1;
        else                       hi = mid;
    }
    return lo;
}

static void bucket_sort(BucketV6 *b) {
    /* insertion sort — fast for small k */
    for (int i = 1; i < b->size; i++) {
        int key = b->data[i], j = i - 1;
        while (j >= 0 && b->data[j] > key) {
            b->data[j+1] = b->data[j]; j--;
        }
        b->data[j+1] = key;
    }
    b->sorted = 1;
    b->dirty  = 1;
    /* update max after sort */
    b->max_val = (b->size > 0) ? b->data[b->size-1] : 0x7fffffff;
}

/* ── Entropy O(k) ───────────────────────────────────── */
static double bucket_entropy(BucketV6 *b) {
    if (!b->dirty) return b->entropy_cache;
    if (b->size <= 1) {
        b->entropy_cache = 0.0; b->dirty = 0; return 0.0;
    }
    int n = b->size;
    int adj = 0;
    for (int i = 0; i < n-1; i++)
        if (b->data[i] > b->data[i+1]) adj++;
    double adj_score = (double)adj / (n-1);

    double sum_d = 0.0;
    for (int i = 0; i < n-1; i++)
        sum_d += abs(b->data[i+1] - b->data[i]);
    double mean_d = sum_d / (n-1);
    double var = 0.0;
    for (int i = 0; i < n-1; i++) {
        double d = abs(b->data[i+1] - b->data[i]) - mean_d;
        var += d * d;
    }
    var /= (n-1);
    int mn = b->data[0], mx = b->data[0];
    for (int i = 1; i < n; i++) {
        if (b->data[i] < mn) mn = b->data[i];
        if (b->data[i] > mx) mx = b->data[i];
    }
    double range = mx - mn;
    double var_score = (range > 0) ? fmin(var/(range*range), 1.0) : 0.0;
    double score = (0.7*adj_score + 0.3*var_score) * 10.0;
    b->entropy_cache = score;
    b->dirty = 0;
    return score;
}

/* ── Threshold tune ─────────────────────────────────── */
static void tune_threshold(EWLR6 *ds, double score) {
    ds->score_history[ds->history_head % EWLR_HISTORY_SIZE] = score;
    ds->history_head++;
    if (ds->history_size < EWLR_HISTORY_SIZE) ds->history_size++;
    if (ds->history_size >= 10) {
        double sum = 0.0;
        for (int i = 0; i < ds->history_size; i++)
            sum += ds->score_history[i];
        double mu = sum / ds->history_size;
        double target = mu * EWLR_THRESHOLD_MULT;
        ds->threshold = (1.0-EWLR_ALPHA)*ds->threshold + EWLR_ALPHA*target;
    }
}

static double decayed_heat(BucketV6 *b) {
    double elapsed = now_sec() - b->last_access;
    return b->heat * pow(EWLR_DECAY_RATE, elapsed);
}

/* ── EWLR6 create/destroy ───────────────────────────── */
EWLR6 *ewlr6_create(void) {
    EWLR6 *ds      = calloc(1, sizeof(EWLR6));
    ds->max_buckets = EWLR_MAX_BUCKETS;
    ds->buckets    = calloc(ds->max_buckets, sizeof(BucketV6*));
    ds->bucket_maxes = calloc(ds->max_buckets, sizeof(int));
    ds->buckets[0] = bucket_create();
    ds->bucket_maxes[0] = 0x7fffffff;
    ds->n_buckets  = 1;
    ds->threshold  = 5.0;
    pthread_rwlock_init(&ds->index_lock, NULL);
    return ds;
}

void ewlr6_destroy(EWLR6 *ds) {
    for (int i = 0; i < ds->n_buckets; i++)
        bucket_destroy(ds->buckets[i]);
    free(ds->buckets);
    free(ds->bucket_maxes);
    pthread_rwlock_destroy(&ds->index_lock);
    free(ds);
}

/* ── BUCKET INDEX: O(log b) find ────────────────────── */
/*
 * Binary search on bucket_maxes[] to find which bucket
 * a value belongs to.
 *
 * bucket_maxes[i] = max value in bucket i
 * Find smallest i where bucket_maxes[i] >= value
 *
 * Complexity: O(log b) = O(log n/k) = O(log n)
 * Was: O(b) = O(n/k) = O(n) linear scan
 */
static int find_bucket(EWLR6 *ds, int value) {
    int lo = 0, hi = ds->n_buckets - 1;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (ds->bucket_maxes[mid] < value) lo = mid + 1;
        else                                hi = mid;
    }
    return lo;
}

/* ── INSERT O(log n) ────────────────────────────────── */
void ewlr6_insert(EWLR6 *ds, int value) {
    ds->total_inserts++;

    /* O(log b) bucket lookup via index — THE KEY FIX */
    pthread_rwlock_rdlock(&ds->index_lock);
    int target = find_bucket(ds, value);
    pthread_rwlock_unlock(&ds->index_lock);

    BucketV6 *b = ds->buckets[target];
    pthread_mutex_lock(&b->lock);

    if (b->size >= b->capacity) bucket_grow(b);

    if (b->sorted) {
        int pos = bucket_bisect(b, value);
        memmove(&b->data[pos+1], &b->data[pos],
                (b->size - pos) * sizeof(int));
        b->data[pos] = value;
    } else {
        b->data[b->size] = value;
    }
    b->size++;
    b->dirty = 1;

    /* update max_val for bucket index */
    if (value > b->max_val || b->max_val == 0x7fffffff)
        b->max_val = value;

    /* split if oversized */
    if (b->size > EWLR_BUCKET_SIZE * 2) {
        pthread_mutex_unlock(&b->lock);

        pthread_rwlock_wrlock(&ds->index_lock);
        if (ds->n_buckets < ds->max_buckets) {
            /* re-acquire after write lock */
            pthread_mutex_lock(&b->lock);
            if (b->size > EWLR_BUCKET_SIZE * 2) {
                /* sort before split so both halves are sorted */
                if (!b->sorted) bucket_sort(b);

                int mid = b->size / 2;
                BucketV6 *nb = bucket_create();
                nb->size     = b->size - mid;
                nb->sorted   = 1;
                memcpy(nb->data, &b->data[mid],
                       nb->size * sizeof(int));
                nb->max_val  = nb->data[nb->size-1];

                b->size    = mid;
                b->max_val = b->data[b->size-1];
                b->dirty   = 1;

                /* insert new bucket after target */
                memmove(&ds->buckets[target+2],
                        &ds->buckets[target+1],
                        (ds->n_buckets-target-1)*sizeof(BucketV6*));
                memmove(&ds->bucket_maxes[target+2],
                        &ds->bucket_maxes[target+1],
                        (ds->n_buckets-target-1)*sizeof(int));

                ds->buckets[target+1]     = nb;
                ds->bucket_maxes[target]  = b->max_val;
                ds->bucket_maxes[target+1]= nb->max_val;
                ds->n_buckets++;

                pthread_mutex_unlock(&b->lock);
            } else {
                pthread_mutex_unlock(&b->lock);
            }
        }
        pthread_rwlock_unlock(&ds->index_lock);
        return;
    }

    /* update bucket index */
    pthread_rwlock_wrlock(&ds->index_lock);
    ds->bucket_maxes[target] = b->max_val;
    pthread_rwlock_unlock(&ds->index_lock);

    pthread_mutex_unlock(&b->lock);
}

/* ── SEARCH O(log n) ────────────────────────────────── */
int ewlr6_search(EWLR6 *ds, int value) {
    ds->total_queries++;
    double t = now_sec();

    /* O(log b) bucket lookup */
    pthread_rwlock_rdlock(&ds->index_lock);
    int start = find_bucket(ds, value);
    int nb    = ds->n_buckets;
    pthread_rwlock_unlock(&ds->index_lock);

    /* search from predicted bucket, expand if needed */
    for (int i = start; i < nb; i++) {
        BucketV6 *b = ds->buckets[i];
        pthread_mutex_lock(&b->lock);

        int found = 0;
        if (b->sorted) {
            int pos = bucket_bisect(b, value);
            found = (pos < b->size && b->data[pos] == value);
        } else {
            for (int j = 0; j < b->size; j++)
                if (b->data[j] == value) { found = 1; break; }
        }

        if (!found) {
            /* if bucket min > value, not here */
            if (b->size > 0 && b->sorted &&
                b->data[0] > value) {
                pthread_mutex_unlock(&b->lock);
                break;
            }
            pthread_mutex_unlock(&b->lock);
            continue;
        }

        b->heat        = decayed_heat(b) + 1.0;
        b->last_access = t;
        double e       = bucket_entropy(b);
        double score   = b->heat * e;
        tune_threshold(ds, score);

        if (e > EWLR_ENTROPY_FLOOR) {
            bucket_sort(b);
            b->heat *= 0.3;
            ds->restructures_floor++;
            pthread_rwlock_wrlock(&ds->index_lock);
            ds->bucket_maxes[i] = b->max_val;
            pthread_rwlock_unlock(&ds->index_lock);
        } else if (ds->total_queries >= EWLR_WARMUP_QUERIES
                   && score > ds->threshold) {
            bucket_sort(b);
            b->heat *= 0.3;
            ds->restructures_lazy++;
            pthread_rwlock_wrlock(&ds->index_lock);
            ds->bucket_maxes[i] = b->max_val;
            pthread_rwlock_unlock(&ds->index_lock);
        }

        pthread_mutex_unlock(&b->lock);
        return 1;
    }
    return 0;
}

/* ── DELETE O(log n) — FIX #4: updates heat + cache ── */
int ewlr6_delete(EWLR6 *ds, int value) {
    pthread_rwlock_rdlock(&ds->index_lock);
    int start = find_bucket(ds, value);
    int nb    = ds->n_buckets;
    pthread_rwlock_unlock(&ds->index_lock);

    for (int i = start; i < nb; i++) {
        BucketV6 *b = ds->buckets[i];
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

        if (pos == -1) {
            if (b->size > 0 && b->sorted && b->data[0] > value) {
                pthread_mutex_unlock(&b->lock);
                break;
            }
            pthread_mutex_unlock(&b->lock);
            continue;
        }

        memmove(&b->data[pos], &b->data[pos+1],
                (b->size - pos - 1) * sizeof(int));
        b->size--;
        b->dirty = 1;  /* FIX #4: mark dirty so entropy recomputes */

        /* FIX #4: decay heat on delete — deleted data is less relevant */
        b->heat *= 0.9;

        /* update max_val */
        if (b->size > 0)
            b->max_val = b->sorted ? b->data[b->size-1] :
                         b->data[0]; /* approximate for unsorted */
        else
            b->max_val = 0x7fffffff;

        /* update bucket index */
        pthread_rwlock_wrlock(&ds->index_lock);
        ds->bucket_maxes[i] = b->max_val;
        pthread_rwlock_unlock(&ds->index_lock);

        pthread_mutex_unlock(&b->lock);
        ds->deletes++;
        return 1;
    }
    return 0;
}

/* ── Stats ──────────────────────────────────────────── */
void ewlr6_print_stats(EWLR6 *ds) {
    long total_r = ds->restructures_lazy + ds->restructures_floor;
    printf("  Buckets          : %d\n",  ds->n_buckets);
    printf("  Total inserts    : %ld\n", ds->total_inserts);
    printf("  Total queries    : %ld\n", ds->total_queries);
    printf("  Total deletes    : %ld\n", ds->deletes);
    printf("  Restructures     : %ld\n", total_r);
    printf("    lazy           : %ld\n", ds->restructures_lazy);
    printf("    hard floor     : %ld\n", ds->restructures_floor);
    printf("  Threshold        : %.4f\n", ds->threshold);
}
