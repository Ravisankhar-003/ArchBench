#ifndef ARCHBENCH_STATS_H
#define ARCHBENCH_STATS_H

#include <math.h>
#include <stddef.h>
#include <stdlib.h>

typedef struct {
    double mean;
    double median;
    double stddev;
    double min;
    double max;
    double p95;
    double cv_pct;   /* Coefficient of variation (%) */
    double ci95;     /* Approximate 95% confidence interval half-width */
    size_t n;
} StatsSummary;

static inline int archbench_cmp_double(const void *a, const void *b) {
    double da = *(const double *)a;
    double db = *(const double *)b;
    if (da < db) return -1;
    if (da > db) return 1;
    return 0;
}

/* Computes summary statistics over `samples[0..n-1]`. Does not mutate input. */
static inline StatsSummary archbench_compute_stats(const double *samples, size_t n) {
    StatsSummary st;
    st.mean = 0.0;
    st.median = 0.0;
    st.stddev = 0.0;
    st.min = 0.0;
    st.max = 0.0;
    st.p95 = 0.0;
    st.cv_pct = 0.0;
    st.ci95 = 0.0;
    st.n = n;

    if (n == 0 || samples == NULL) {
        return st;
    }

    double sum = 0.0;
    double *sorted = (double *)malloc(n * sizeof(double));
    if (sorted == NULL) {
        return st;
    }

    for (size_t i = 0; i < n; i++) {
        sum += samples[i];
        sorted[i] = samples[i];
    }

    qsort(sorted, n, sizeof(double), archbench_cmp_double);

    st.mean = sum / (double)n;
    st.min = sorted[0];
    st.max = sorted[n - 1];

    if (n % 2 == 1) {
        st.median = sorted[n / 2];
    } else {
        st.median = 0.5 * (sorted[n / 2 - 1] + sorted[n / 2]);
    }

    /* Linear interpolation for 95th percentile */
    double p_idx = 0.95 * (double)(n - 1);
    size_t lo = (size_t)floor(p_idx);
    size_t hi = (size_t)ceil(p_idx);
    double frac = p_idx - (double)lo;
    st.p95 = sorted[lo] * (1.0 - frac) + sorted[hi] * frac;

    if (n > 1) {
        double sq_diff = 0.0;
        for (size_t i = 0; i < n; i++) {
            double d = samples[i] - st.mean;
            sq_diff += d * d;
        }
        st.stddev = sqrt(sq_diff / (double)(n - 1));
        st.ci95 = 1.96 * st.stddev / sqrt((double)n);
    }

    if (st.mean > 0.0) {
        st.cv_pct = (st.stddev / st.mean) * 100.0;
    }

    free(sorted);
    return st;
}

#endif /* ARCHBENCH_STATS_H */
