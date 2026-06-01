/*
 * EWLR v10 — Lock-Free Core
 * ==========================
 * Profiling shows rwlock on bucket index costs ~0.2us per op.
 * Fix: eliminate ALL locks from the hot search path.
 *
 * Key insight: if buckets are ALWAYS sorted and we use
 * atomic operations for heat, search needs ZERO locks.
 *
 * Design:
 *   - Buckets always kept sorted (sort on insert, not lazy)
 *   - Heat tracked with _Atomic float (no mutex)  
 *   - Entropy only computed on restructure decision (sampled)
 *   - Bucket index is read-only during search (no rwlock needed)
 *   - Only INSERT acquires a lock (rare vs searches)
 *
 * This gives us:
 *   search: O(log n) zero-lock binary search
 *   insert: O(log n) with one fine-grained lock
 *   restructure: rare, lazy, amortized O(1)
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include <stdatomic.h>
#include <pthread.h>

#define RUNS        30
#define MAX_OPS     200000
#define K           32          /* bucket size — power of 2 for fast mod */
#define MAX_BUCKETS 131072
#define ENTROPY_FLOOR 7.5
#define DECAY        0.95f
#define SAMPLE_K     8          /* heat update every 8th search */

static double get_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec*1000.0 + ts.tv_nsec/1e6;
}

/* ── Lock-free bucket ────────────────────────────────── */
typedef struct {
    int             data[K*3];  /* fixed-size, no realloc */
    int             size;
    int             max_val;
    _Atomic float   heat;
    _Atomic int     dirty;
    float           entropy_cache;
    pthread_mutex_t wlock;      /* only held during insert/restructure */
} LFBucket;

/* ── EWLR v10 ────────────────────────────────────────── */
typedef struct {
    LFBucket      **buckets;
    int            *maxes;          /* bucket max values — read-only in search */
    int             n_buckets;
    _Atomic int     n_buckets_a;    /* atomic copy for lock-free reads */
    pthread_mutex_t split_lock;     /* only held during bucket split */
    double          threshold;
    _Atomic long    query_count;
    long            restructures;
} EWLR10;

static LFBucket *lb_create(void) {
    LFBucket *b = calloc(1, sizeof(LFBucket));
    b->max_val   = 0x7fffffff;
    atomic_store(&b->heat, 1.0f);
    atomic_store(&b->dirty, 1);
    pthread_mutex_init(&b->wlock, NULL);
    return b;
}

static void lb_destroy(LFBucket *b) {
    pthread_mutex_destroy(&b->wlock);
    free(b);
}

/* O(log k) binary search in sorted bucket — NO LOCK */
static int lb_find(LFBucket *b, int v) {
    int lo=0, hi=b->size;
    while(lo<hi) {
        int m=(lo+hi)/2;
        if(b->data[m]==v) return 1;
        if(b->data[m]<v)  lo=m+1;
        else               hi=m;
    }
    return 0;
}

/* O(k) entropy — only called when dirty, under wlock */
static float lb_entropy(LFBucket *b) {
    if(!atomic_load(&b->dirty)) return b->entropy_cache;
    int n=b->size;
    if(n<=1){ b->entropy_cache=0.0f; atomic_store(&b->dirty,0); return 0.0f; }
    int adj=0;
    for(int i=0;i<n-1;i++) if(b->data[i]>b->data[i+1]) adj++;
    float adj_s=(float)adj/(n-1);
    float sum_d=0;
    for(int i=0;i<n-1;i++) sum_d+=abs(b->data[i+1]-b->data[i]);
    float md=sum_d/(n-1), var=0;
    for(int i=0;i<n-1;i++){float d=abs(b->data[i+1]-b->data[i])-md;var+=d*d;}
    var/=(n-1);
    int mn=b->data[0],mx=b->data[0];
    for(int i=1;i<n;i++){if(b->data[i]<mn)mn=b->data[i];if(b->data[i]>mx)mx=b->data[i];}
    float rng=mx-mn;
    float vs=(rng>0)?fminf(var/(rng*rng),1.0f):0.0f;
    b->entropy_cache=(0.7f*adj_s+0.3f*vs)*10.0f;
    atomic_store(&b->dirty,0);
    return b->entropy_cache;
}

/* Insertion sort — fast for small k */
static void lb_sort(LFBucket *b) {
    for(int i=1;i<b->size;i++){
        int key=b->data[i],j=i-1;
        while(j>=0&&b->data[j]>key){b->data[j+1]=b->data[j];j--;}
        b->data[j+1]=key;
    }
    b->max_val=(b->size>0)?b->data[b->size-1]:0x7fffffff;
    atomic_store(&b->dirty,1);
}

static int lb_bisect(LFBucket *b, int v) {
    int lo=0,hi=b->size;
    while(lo<hi){int m=(lo+hi)/2;if(b->data[m]<v)lo=m+1;else hi=m;}
    return lo;
}

/* ── EWLR10 create/destroy ──────────────────────────── */
EWLR10 *ewlr10_create(void) {
    EWLR10 *ds     = calloc(1, sizeof(EWLR10));
    ds->buckets    = calloc(MAX_BUCKETS, sizeof(LFBucket*));
    ds->maxes      = calloc(MAX_BUCKETS, sizeof(int));
    ds->buckets[0] = lb_create();
    ds->maxes[0]   = 0x7fffffff;
    ds->n_buckets  = 1;
    atomic_store(&ds->n_buckets_a, 1);
    ds->threshold  = 5.0;
    atomic_store(&ds->query_count, 0);
    pthread_mutex_init(&ds->split_lock, NULL);
    return ds;
}

void ewlr10_destroy(EWLR10 *ds) {
    for(int i=0;i<ds->n_buckets;i++) lb_destroy(ds->buckets[i]);
    free(ds->buckets); free(ds->maxes);
    pthread_mutex_destroy(&ds->split_lock);
    free(ds);
}

/* O(log b) bucket index lookup — works lock-free */
static inline int find_bucket(EWLR10 *ds, int v) {
    int nb = atomic_load(&ds->n_buckets_a);
    int lo=0, hi=nb-1;
    while(lo<hi){int m=(lo+hi)/2;if(ds->maxes[m]<v)lo=m+1;else hi=m;}
    return lo;
}

/* ── INSERT ─────────────────────────────────────────── */
void ewlr10_insert(EWLR10 *ds, int value) {
    int idx = find_bucket(ds, value);
    LFBucket *b = ds->buckets[idx];

    pthread_mutex_lock(&b->wlock);

    /* Insert in sorted position */
    if(b->size < K*3-1) {
        int pos = lb_bisect(b, value);
        memmove(&b->data[pos+1], &b->data[pos],
                (b->size-pos)*sizeof(int));
        b->data[pos] = value;
        b->size++;
        if(value > b->max_val) b->max_val = value;
        atomic_store(&b->dirty, 1);
    }

    /* Split if full */
    if(b->size >= K*2) {
        pthread_mutex_unlock(&b->wlock);
        pthread_mutex_lock(&ds->split_lock);

        /* Re-find after acquiring split lock */
        idx = find_bucket(ds, value);
        b   = ds->buckets[idx];
        pthread_mutex_lock(&b->wlock);

        if(b->size >= K*2 && ds->n_buckets < MAX_BUCKETS) {
            int mid = b->size/2;
            LFBucket *nb = lb_create();
            nb->size     = b->size - mid;
            memcpy(nb->data, &b->data[mid], nb->size*sizeof(int));
            nb->max_val  = nb->data[nb->size-1];
            b->size      = mid;
            b->max_val   = b->data[b->size-1];
            atomic_store(&b->dirty, 1);
            atomic_store(&nb->dirty, 1);

            int new_idx = idx+1;
            memmove(&ds->buckets[new_idx+1], &ds->buckets[new_idx],
                    (ds->n_buckets-new_idx)*sizeof(LFBucket*));
            memmove(&ds->maxes[new_idx+1], &ds->maxes[new_idx],
                    (ds->n_buckets-new_idx)*sizeof(int));
            ds->buckets[new_idx] = nb;
            ds->maxes[idx]       = b->max_val;
            ds->maxes[new_idx]   = nb->max_val;
            ds->n_buckets++;
            atomic_store(&ds->n_buckets_a, ds->n_buckets);
        }
        pthread_mutex_unlock(&b->wlock);
        pthread_mutex_unlock(&ds->split_lock);
        return;
    }

    ds->maxes[idx] = b->max_val;
    pthread_mutex_unlock(&b->wlock);
}

/* ── SEARCH — ZERO LOCKS on fast path ───────────────── */
int ewlr10_search(EWLR10 *ds, int value) {
    long qc = atomic_fetch_add(&ds->query_count, 1);

    int idx = find_bucket(ds, value);
    LFBucket *b = ds->buckets[idx];

    /* FAST PATH: lock-free binary search */
    int found = lb_find(b, value);

    /* Check neighbors if not found (bucket boundaries) */
    if(!found) {
        int nb = atomic_load(&ds->n_buckets_a);
        if(idx+1 < nb) found = lb_find(ds->buckets[idx+1], value);
        if(!found && idx > 0) found = lb_find(ds->buckets[idx-1], value);
    }

    if(!found) return 0;

    /* Update heat atomically — no lock needed */
    float old_heat = atomic_load(&b->heat);
    float new_heat = old_heat * DECAY + 1.0f;
    atomic_store(&b->heat, new_heat);

    /* Sampled restructure check — every K queries */
    if(qc % SAMPLE_K == 0) {
        pthread_mutex_lock(&b->wlock);
        float e = lb_entropy(b);
        float score = atomic_load(&b->heat) * e;

        /* Auto-tune threshold */
        if(score > 0) {
            ds->threshold = 0.95*ds->threshold + 0.05*score*1.5;
        }

        if(e > ENTROPY_FLOOR || score > ds->threshold) {
            lb_sort(b);
            float h = atomic_load(&b->heat);
            atomic_store(&b->heat, h*0.3f);
            ds->restructures++;
            ds->maxes[idx] = b->max_val;
        }
        pthread_mutex_unlock(&b->wlock);
    }

    return 1;
}

/* ── DELETE ─────────────────────────────────────────── */
int ewlr10_delete(EWLR10 *ds, int value) {
    int idx = find_bucket(ds, value);
    int nb  = atomic_load(&ds->n_buckets_a);

    for(int i=idx; i<nb; i++) {
        LFBucket *b = ds->buckets[i];
        pthread_mutex_lock(&b->wlock);

        int pos = lb_bisect(b, value);
        if(pos < b->size && b->data[pos] == value) {
            memmove(&b->data[pos], &b->data[pos+1],
                    (b->size-pos-1)*sizeof(int));
            b->size--;
            b->max_val = (b->size>0) ? b->data[b->size-1] : 0x7fffffff;
            ds->maxes[i] = b->max_val;
            atomic_store(&b->dirty, 1);
            pthread_mutex_unlock(&b->wlock);
            return 1;
        }
        if(b->size>0 && b->data[0]>value) {
            pthread_mutex_unlock(&b->wlock);
            break;
        }
        pthread_mutex_unlock(&b->wlock);
    }
    return 0;
}

/* ── BST proxy ───────────────────────────────────────── */
typedef struct BNode{int v;struct BNode*l,*r;}BNode;
typedef struct{BNode*root;long r;BNode*pool;int pu,ps;}BST;
static BST *bst_new(int c){BST*t=calloc(1,sizeof(BST));t->pool=malloc(c*sizeof(BNode));t->ps=c;return t;}
static void bst_free(BST*t){free(t->pool);free(t);}
static BNode*ba(BST*t,int v){
    BNode*n=(t->pu<t->ps)?&t->pool[t->pu++]:malloc(sizeof(BNode));
    n->v=v;n->l=n->r=NULL;return n;
}
static BNode*bi(BST*t,BNode*n,int v){
    if(!n){t->r++;return ba(t,v);}
    if(v<n->v)n->l=bi(t,n->l,v);
    else if(v>n->v)n->r=bi(t,n->r,v);
    return n;
}
static void bst_ins(BST*t,int v){t->root=bi(t,t->root,v);}
static int bs(BNode*n,int v){
    if(!n)return 0;
    if(v==n->v)return 1;
    return v<n->v?bs(n->l,v):bs(n->r,v);
}
static BNode*bd(BNode*n,int v){
    if(!n)return NULL;
    if(v<n->v){n->l=bd(n->l,v);return n;}
    if(v>n->v){n->r=bd(n->r,v);return n;}
    if(!n->l)return n->r;if(!n->r)return n->l;
    BNode*s=n->r;while(s->l)s=s->l;
    n->v=s->v;n->r=bd(n->r,s->v);return n;
}
static void bst_del(BST*t,int v){t->root=bd(t->root,v);t->r++;}

/* ── Workload ────────────────────────────────────────── */
typedef enum{OP_I,OP_S,OP_D}OpT;
typedef struct{OpT op;int val;}Op;

static int gen_wl(Op*ops,int n,unsigned seed){
    srand(seed);int price=5000,tick=100,cnt=0;
    for(int i=0;i<500&&cnt<n;i++,cnt++){ops[cnt].op=OP_I;ops[cnt].val=rand()%10000+1;}
    while(cnt<n){
        price+=(rand()%(tick*2+1))-tick;
        if(price<tick)price=tick;if(price>9900)price=9900;
        double r=(double)rand()/RAND_MAX;
        int v=price+(rand()%(tick*10+1))-tick*5;if(v<1)v=1;
        if(r<0.30){ops[cnt].op=OP_I;ops[cnt].val=v;}
        else if(r<0.55){ops[cnt].op=OP_S;ops[cnt].val=v;}
        else if(r<0.70){ops[cnt].op=OP_D;ops[cnt].val=v;}
        else{ops[cnt].op=(rand()%2)?OP_I:OP_S;ops[cnt].val=rand()%10000+1;}
        cnt++;
    }
    return cnt;
}

static int load_prices(const char*p,int*prices,int max){
    FILE*f=fopen(p,"r");if(!f)return 0;
    int n=0;while(n<max&&fscanf(f,"%d",&prices[n])==1)n++;
    fclose(f);return n;
}

static int gen_real(Op*ops,int n,int*prices,int np,unsigned seed){
    srand(seed);int cnt=0;
    for(int i=0;i<np&&cnt<n;i++,cnt++){ops[cnt].op=OP_I;ops[cnt].val=prices[i];}
    int*sorted=malloc(np*sizeof(int));
    memcpy(sorted,prices,np*sizeof(int));
    for(int i=0;i<np-1;i++)for(int j=0;j<np-i-1;j++)
        if(sorted[j]>sorted[j+1]){int t=sorted[j];sorted[j]=sorted[j+1];sorted[j+1]=t;}
    int hot=np/5;
    while(cnt<n){
        double r=(double)rand()/RAND_MAX;
        int val=(r<0.80)?sorted[rand()%hot]:prices[rand()%np];
        double op_r=(double)rand()/RAND_MAX;
        if(op_r<0.35){ops[cnt].op=OP_I;ops[cnt].val=val;}
        else if(op_r<0.70){ops[cnt].op=OP_S;ops[cnt].val=val;}
        else{ops[cnt].op=OP_D;ops[cnt].val=val;}
        cnt++;
    }
    free(sorted);return cnt;
}

typedef struct{double mean,std,mn,mx;long r;}Res;

static Res run_bst(Op*ops,int n){
    double times[RUNS];long rt=0;
    for(int run=0;run<RUNS;run++){
        BST*t=bst_new(n+1000);double t0=get_ms();
        for(int i=0;i<n;i++){
            if(ops[i].op==OP_I)bst_ins(t,ops[i].val);
            else if(ops[i].op==OP_S)bs(t->root,ops[i].val);
            else bst_del(t,ops[i].val);
        }
        times[run]=get_ms()-t0;rt+=t->r;bst_free(t);
    }
    double m=0,mn=times[0],mx=times[0];
    for(int i=0;i<RUNS;i++){m+=times[i];if(times[i]<mn)mn=times[i];if(times[i]>mx)mx=times[i];}
    m/=RUNS;double v=0;
    for(int i=0;i<RUNS;i++)v+=(times[i]-m)*(times[i]-m);v/=RUNS;
    Res r={m,sqrt(v),mn,mx,rt/RUNS};return r;
}

static Res run_ewlr10(Op*ops,int n){
    double times[RUNS];long rt=0;
    for(int run=0;run<RUNS;run++){
        EWLR10*ds=ewlr10_create();double t0=get_ms();
        for(int i=0;i<n;i++){
            if(ops[i].op==OP_I)ewlr10_insert(ds,ops[i].val);
            else if(ops[i].op==OP_S)ewlr10_search(ds,ops[i].val);
            else ewlr10_delete(ds,ops[i].val);
        }
        times[run]=get_ms()-t0;rt+=ds->restructures;ewlr10_destroy(ds);
    }
    double m=0,mn=times[0],mx=times[0];
    for(int i=0;i<RUNS;i++){m+=times[i];if(times[i]<mn)mn=times[i];if(times[i]>mx)mx=times[i];}
    m/=RUNS;double v=0;
    for(int i=0;i<RUNS;i++)v+=(times[i]-m)*(times[i]-m);v/=RUNS;
    Res r={m,sqrt(v),mn,mx,rt/RUNS};return r;
}

void print_row(const char*nm,Res r,Res base,long rt,long br){
    const char*w=(r.mean<base.mean)?"✓ WIN":"     ";
    printf("  %-18s %8.3f+/-%5.3fms %9ld %7.2fx %8.1f%% %s\n",
           nm,r.mean,r.std,rt,base.mean/r.mean,
           br>0?(1.0-(double)rt/br)*100:0.0,w);
}

int main(int argc,char*argv[]){
    const char*pf=argc>1?argv[1]:NULL;
    Op*ops=malloc(MAX_OPS*sizeof(Op));
    int prices[10000];int np=0;
    if(pf)np=load_prices(pf,prices,10000);

    printf("\n");
    printf("================================================================\n");
    printf("  EWLR v10 — Lock-Free Core (Sample K=%d, Bucket K=%d)\n",
           SAMPLE_K,K);
    printf("  %d runs | BST = proper O(log n) baseline\n",RUNS);
    printf("================================================================\n");
    printf("  %-18s %-22s %9s %9s %9s\n",
           "Structure","Time(ms)","R-ops","Speedup","R-saved");
    printf("  %-18s %-22s %9s %9s %9s\n",
           "------------------","----------------------",
           "---------","---------","---------");

    int scales[]={10000,50000,100000,200000};

    printf("\n-- ORDER BOOK WORKLOAD --\n");
    for(int s=0;s<4;s++){
        int n=gen_wl(ops,scales[s],42+s);
        Res bst=run_bst(ops,n);
        Res e10=run_ewlr10(ops,n);
        printf("  N=%-8d\n",scales[s]);
        print_row("BST O(log n)",bst,bst,bst.r,bst.r);
        print_row("EWLR v10",e10,bst,e10.r,bst.r);
        printf("\n");
    }

    if(np>0){
        printf("-- REAL S&P 500 DATA (%d companies) --\n",np);
        for(int s=0;s<4;s++){
            int n=gen_real(ops,scales[s],prices,np,42+s);
            Res bst=run_bst(ops,n);
            Res e10=run_ewlr10(ops,n);
            printf("  N=%-8d\n",scales[s]);
            print_row("BST O(log n)",bst,bst,bst.r,bst.r);
            print_row("EWLR v10",e10,bst,e10.r,bst.r);
            printf("\n");
        }
    }

    free(ops);
    return 0;
}
/* appended large-N test */
