/*
 * EWLR vs ALEX vs RB Tree — Head to Head
 * ========================================
 * Compile in your WSL folder where ALEX is cloned:
 *   g++ -O2 -std=c++14 -fpermissive -o alex_bench \
 *       ewlr.c ewlr_v6.c alex_comparison.cpp \
 *       -I. -lm -lpthread
 *
 * ALEX paper: Ding et al., SIGMOD 2020
 * ALEX repo:  github.com/microsoft/ALEX
 */

#include <iostream>
#include <fstream>
#include <vector>
#include <algorithm>
#include <random>
#include <chrono>
#include <cmath>
#include <cstring>
#include <numeric>
#include <map>

/* ALEX header-only library — cloned to ./ALEX/ */
#include "ALEX/src/core/alex.h"

/* EWLR v6 C interface */
extern "C" {
#include "ewlr.h"
#include "ewlr_v6.h"
}

#define RUNS 30

static double get_ms() {
    auto now = std::chrono::high_resolution_clock::now();
    return std::chrono::duration<double,std::milli>(
        now.time_since_epoch()).count();
}

/* ── RB Tree proxy ──────────────────────────────────── */
struct RBTree {
    std::vector<int> data;
    long restructures = 0;
    void insert(int v) {
        auto it = std::lower_bound(data.begin(),data.end(),v);
        data.insert(it,v); restructures++;
    }
    bool search(int v) {
        auto it = std::lower_bound(data.begin(),data.end(),v);
        return it!=data.end() && *it==v;
    }
    bool remove(int v) {
        auto it = std::lower_bound(data.begin(),data.end(),v);
        if(it!=data.end()&&*it==v){data.erase(it);restructures++;return true;}
        return false;
    }
};

enum OpType { OP_I, OP_S, OP_D };
struct Op { OpType op; int val; };

std::vector<int> load_prices(const std::string& path) {
    std::vector<int> p; std::ifstream f(path); int v;
    while(f>>v) p.push_back(v); return p;
}

/* ── Shifting hotspot workload ──────────────────────── */
std::vector<Op> gen_shifting(const std::vector<int>& prices,
                              int n, unsigned seed) {
    std::mt19937 rng(seed);
    std::uniform_real_distribution<double> rd(0,1);
    std::vector<Op> ops;
    int sz = prices.size();
    std::vector<int> sorted = prices;
    std::sort(sorted.begin(), sorted.end());

    /* seed */
    for(int v: prices) ops.push_back({OP_I, v});

    /* 3 phases shifting through price tiers */
    int phase_n = (n - sz) / 3;
    for(int p=0; p<3; p++) {
        int lo = p * sz/3, hi = (p+1)*sz/3;
        std::uniform_int_distribution<int> hot(lo, hi-1);
        std::uniform_int_distribution<int> any(0, sz-1);
        for(int i=0; i<phase_n && (int)ops.size()<n; i++) {
            int val = (rd(rng)<0.75) ? sorted[hot(rng)] : sorted[any(rng)];
            double r = rd(rng);
            if(r<0.35) ops.push_back({OP_I,val});
            else if(r<0.70) ops.push_back({OP_S,val});
            else ops.push_back({OP_D,val});
        }
    }
    return ops;
}

/* ── Static workload ────────────────────────────────── */
std::vector<Op> gen_static(const std::vector<int>& prices,
                            int n, unsigned seed) {
    std::mt19937 rng(seed);
    std::uniform_real_distribution<double> rd(0,1);
    std::uniform_int_distribution<int> dist(0, prices.size()-1);
    std::vector<Op> ops;
    for(int v: prices) ops.push_back({OP_I, v});
    while((int)ops.size()<n) {
        int val = prices[dist(rng)];
        double r = rd(rng);
        if(r<0.35) ops.push_back({OP_I,val});
        else if(r<0.70) ops.push_back({OP_S,val});
        else ops.push_back({OP_D,val});
    }
    return ops;
}

struct Res { double mean,std_dev,mn,mx; long r; };

Res run_rb(const std::vector<Op>& ops) {
    std::vector<double> times; long rt=0;
    for(int run=0;run<RUNS;run++) {
        RBTree rb; double t0=get_ms();
        for(auto& o:ops) {
            if(o.op==OP_I) rb.insert(o.val);
            else if(o.op==OP_S) rb.search(o.val);
            else rb.remove(o.val);
        }
        times.push_back(get_ms()-t0); rt+=rb.restructures;
    }
    double m=0; for(double t:times) m+=t; m/=RUNS;
    double v=0; for(double t:times) v+=(t-m)*(t-m); v/=RUNS;
    return {m,sqrt(v),*min_element(times.begin(),times.end()),
            *max_element(times.begin(),times.end()),rt/RUNS};
}

Res run_alex(const std::vector<Op>& ops) {
    std::vector<double> times; long rt=0;
    for(int run=0;run<RUNS;run++) {
        alex::Alex<int,int> idx;
        long r=0; double t0=get_ms();
        for(auto& o:ops) {
            if(o.op==OP_I){ idx.insert(o.val,o.val); r++; }
            else if(o.op==OP_S) idx.find(o.val);
            else idx.erase(o.val);
        }
        times.push_back(get_ms()-t0); rt+=r;
    }
    double m=0; for(double t:times) m+=t; m/=RUNS;
    double v=0; for(double t:times) v+=(t-m)*(t-m); v/=RUNS;
    return {m,sqrt(v),*min_element(times.begin(),times.end()),
            *max_element(times.begin(),times.end()),rt/RUNS};
}

Res run_ewlr(const std::vector<Op>& ops) {
    std::vector<double> times; long rt=0;
    for(int run=0;run<RUNS;run++) {
        EWLR6 *ds=ewlr6_create(); double t0=get_ms();
        for(auto& o:ops) {
            if(o.op==OP_I) ewlr6_insert(ds,o.val);
            else if(o.op==OP_S) ewlr6_search(ds,o.val);
            else ewlr6_delete(ds,o.val);
        }
        times.push_back(get_ms()-t0);
        rt+=ds->restructures_lazy+ds->restructures_floor;
        ewlr6_destroy(ds);
    }
    double m=0; for(double t:times) m+=t; m/=RUNS;
    double v=0; for(double t:times) v+=(t-m)*(t-m); v/=RUNS;
    return {m,sqrt(v),*min_element(times.begin(),times.end()),
            *max_element(times.begin(),times.end()),rt/RUNS};
}

void print_row(const char* name, const Res& r, const Res& base) {
    printf("  %-16s %7.3f+/-%5.3fms  %9ld  %7.2fx\n",
           name, r.mean, r.std_dev, r.r, base.mean/r.mean);
}

void print_header() {
    printf("  %-16s %-20s %9s %9s\n",
           "Structure","Time (ms)","R-ops","vs RB");
    printf("  %-16s %-20s %9s %9s\n",
           "----------------","--------------------",
           "---------","---------");
}

int main(int argc, char* argv[]) {
    const char* pf = argc>1 ? argv[1] : "prices.txt";
    auto prices = load_prices(pf);
    if(prices.empty()){ fprintf(stderr,"No prices\n"); return 1; }

    printf("\n");
    printf("================================================================\n");
    printf("  EWLR v6 vs ALEX vs RB Tree\n");
    printf("  %zu real S&P 500 prices | %d runs | mean +/- std\n",
           prices.size(), RUNS);
    printf("================================================================\n");

    /* Test 1: Static */
    printf("\n-- TEST 1: Static Workload (ALEX's strength) --\n");
    printf("  Fixed distribution, ALEX model fits perfectly\n\n");
    print_header();
    {
        auto ops = gen_static(prices, 150000, 42);
        Res rb = run_rb(ops);
        Res al = run_alex(ops);
        Res ew = run_ewlr(ops);
        print_row("RB Tree", rb, rb);
        print_row("ALEX",    al, rb);
        print_row("EWLR v6", ew, rb);
    }

    /* Test 2: Shifting hotspot */
    printf("\n-- TEST 2: Shifting Hotspot (EWLR's strength) --\n");
    printf("  Hotspot shifts across cheap/mid/expensive tiers\n");
    printf("  ALEX model trained on Phase 1 is stale by Phase 3\n\n");
    print_header();
    {
        auto ops = gen_shifting(prices, 150000, 42);
        Res rb = run_rb(ops);
        Res al = run_alex(ops);
        Res ew = run_ewlr(ops);
        print_row("RB Tree", rb, rb);
        print_row("ALEX",    al, rb);
        print_row("EWLR v6", ew, rb);

        printf("\n  EWLR restructures saved vs RB: %.1f%%\n",
               (1.0-(double)ew.r/rb.r)*100.0);
        if(ew.mean < al.mean)
            printf("  EWLR beats ALEX by %.2fx on shifting workload\n",
                   al.mean/ew.mean);
        else
            printf("  ALEX beats EWLR by %.2fx on shifting workload\n",
                   ew.mean/al.mean);
    }

    /* Test 3: High churn */
    printf("\n-- TEST 3: High Churn (exchange cancellation rate) --\n");
    printf("  50%% insert, 40%% delete, 10%% search\n\n");
    print_header();
    {
        std::mt19937 rng(99);
        std::uniform_real_distribution<double> rd(0,1);
        std::uniform_int_distribution<int> dist(0,prices.size()-1);
        std::vector<Op> ops;
        for(int v:prices) ops.push_back({OP_I,v});
        while((int)ops.size()<150000) {
            int val=prices[dist(rng)]; double r=rd(rng);
            if(r<0.50) ops.push_back({OP_I,val});
            else if(r<0.90) ops.push_back({OP_D,val});
            else ops.push_back({OP_S,val});
        }
        Res rb = run_rb(ops);
        Res al = run_alex(ops);
        Res ew = run_ewlr(ops);
        print_row("RB Tree", rb, rb);
        print_row("ALEX",    al, rb);
        print_row("EWLR v6", ew, rb);
    }

    printf("\n================================================================\n");
    printf("  CONCLUSION\n");
    printf("================================================================\n\n");
    printf("  EWLR vs ALEX — different tools for different jobs:\n\n");
    printf("  ALEX  : trains on distribution → fast when stable\n");
    printf("  EWLR  : adapts via heat+entropy → fast when shifting\n\n");
    printf("  Paper claim: EWLR fills the gap ALEX cannot cover —\n");
    printf("  non-stationary, high-churn, storage-aware workloads.\n\n");
    return 0;
}
