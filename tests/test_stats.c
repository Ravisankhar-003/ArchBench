#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "../src/stats.h"
#include "../src/timer.h"

static int approx_eq(double a, double b, double eps) {
    return fabs(a - b) < eps;
}

static void test_stats_odd(void) {
    double data[] = { 10.0, 2.0, 8.0, 4.0, 6.0 };
    StatsSummary s = archbench_compute_stats(data, 5);
    assert(s.n == 5);
    assert(approx_eq(s.mean, 6.0, 1e-9));
    assert(approx_eq(s.median, 6.0, 1e-9));
    assert(approx_eq(s.min, 2.0, 1e-9));
    assert(approx_eq(s.max, 10.0, 1e-9));
    assert(approx_eq(s.stddev, sqrt(10.0), 1e-9));
    assert(approx_eq(s.p95, 9.6, 1e-9));
    assert(approx_eq(s.cv_pct, (sqrt(10.0) / 6.0) * 100.0, 1e-9));
    assert(approx_eq(s.ci95, 1.96 * sqrt(10.0) / sqrt(5.0), 1e-9));
    assert(approx_eq(data[0], 10.0, 1e-9));
    assert(approx_eq(data[1], 2.0, 1e-9));
    printf("[PASS] test_stats_odd\n");
}

static void test_stats_even(void) {
    double data[] = { 1.0, 3.0, 5.0, 7.0 };
    StatsSummary s = archbench_compute_stats(data, 4);
    assert(approx_eq(s.mean, 4.0, 1e-9));
    assert(approx_eq(s.median, 4.0, 1e-9));
    assert(approx_eq(s.min, 1.0, 1e-9));
    assert(approx_eq(s.max, 7.0, 1e-9));
    assert(approx_eq(s.p95, 6.7, 1e-9));
    printf("[PASS] test_stats_even\n");
}

static void test_stats_duplicates_and_zero(void) {
    double zeros[] = { 0.0, 0.0, 0.0 };
    StatsSummary sz = archbench_compute_stats(zeros, 3);
    assert(approx_eq(sz.mean, 0.0, 1e-9));
    assert(approx_eq(sz.median, 0.0, 1e-9));
    assert(approx_eq(sz.stddev, 0.0, 1e-9));
    assert(approx_eq(sz.cv_pct, 0.0, 1e-9));
    printf("[PASS] test_stats_duplicates_and_zero\n");
}

static void test_stats_single_and_empty(void) {
    double single[] = { 42.5 };
    StatsSummary s1 = archbench_compute_stats(single, 1);
    assert(approx_eq(s1.mean, 42.5, 1e-9));
    assert(approx_eq(s1.median, 42.5, 1e-9));
    assert(approx_eq(s1.stddev, 0.0, 1e-9));
    assert(approx_eq(s1.ci95, 0.0, 1e-9));

    StatsSummary s0 = archbench_compute_stats(NULL, 0);
    assert(s0.n == 0);
    assert(approx_eq(s0.mean, 0.0, 1e-9));
    printf("[PASS] test_stats_single_and_empty\n");
}

static void test_timer_monotonic(void) {
    ArchTimer t;
    archbench_timer_init(&t);
    archbench_timer_start(&t);
    volatile uint64_t x = 0;
    for (uint64_t i = 0; i < 100000; i++) {
        x += i;
    }
    TimerSample s = archbench_timer_stop(&t);
    (void)x;
    assert(s.elapsed_ns >= 0.0);
#if ARCHBENCH_HAS_RDTSC
    assert(s.elapsed_cycles > 0);
#endif
    printf("[PASS] test_timer_monotonic (%.1f ns, %llu cycles)\n",
           s.elapsed_ns, (unsigned long long)s.elapsed_cycles);
}

int main(void) {
    printf("Running ArchBench unit tests...\n");
    test_stats_odd();
    test_stats_even();
    test_stats_duplicates_and_zero();
    test_stats_single_and_empty();
    test_timer_monotonic();
    printf("All unit tests passed!\n");
    return 0;
}
