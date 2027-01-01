#ifndef ARCHBENCH_TIMER_H
#define ARCHBENCH_TIMER_H

#include <stdint.h>

#ifdef _WIN32
  #define WIN32_LEAN_AND_MEAN
  #include <windows.h>
#else
  #include <time.h>
#endif

/* Memory/instruction fence to prevent out-of-order RDTSC reordering */
#if (defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)) && defined(_MSC_VER)
  #include <intrin.h>
#endif

static inline void archbench_lfence(void) {
#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
  #if defined(_MSC_VER)
    _mm_lfence();
  #else
    __asm__ volatile("lfence" ::: "memory");
  #endif
#endif
}

#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
  #if defined(_MSC_VER)
    static inline uint64_t archbench_rdtsc(void) {
        _mm_lfence();
        return __rdtsc();
    }
  #else
    static inline uint64_t archbench_rdtsc(void) {
        unsigned int lo, hi;
        __asm__ volatile("lfence\n\trdtsc" : "=a"(lo), "=d"(hi) : : "memory");
        return ((uint64_t)hi << 32) | lo;
    }
  #endif
  #define ARCHBENCH_HAS_RDTSC 1
#else
  static inline uint64_t archbench_rdtsc(void) { return 0; }
  #define ARCHBENCH_HAS_RDTSC 0
#endif

/* Compiler barrier to prevent dead-code elimination & loop hoisting */
static inline void archbench_do_not_optimize_u64(uint64_t value) {
#if defined(__GNUC__) || defined(__clang__)
    __asm__ volatile("" : : "r"(value) : "memory");
#else
    volatile uint64_t sink = value;
    (void)sink;
#endif
}

static inline void archbench_clobber_memory(void) {
#if defined(__GNUC__) || defined(__clang__)
    __asm__ volatile("" : : : "memory");
#endif
}

typedef struct {
#ifdef _WIN32
    LARGE_INTEGER freq;
    LARGE_INTEGER start;
#else
    struct timespec start;
#endif
    uint64_t start_cycles;
} ArchTimer;

static inline void archbench_timer_init(ArchTimer *t) {
#ifdef _WIN32
    QueryPerformanceFrequency(&t->freq);
#else
    (void)t;
#endif
}

static inline void archbench_timer_start(ArchTimer *t) {
    archbench_clobber_memory();
#ifdef _WIN32
    QueryPerformanceCounter(&t->start);
#else
    clock_gettime(CLOCK_MONOTONIC, &t->start);
#endif
    /* Serialized RDTSC placed immediately before the measured region */
    t->start_cycles = archbench_rdtsc();
}

typedef struct {
    double elapsed_ns;
    uint64_t elapsed_cycles;
} TimerSample;

static inline TimerSample archbench_timer_stop(const ArchTimer *t) {
    TimerSample s;
    /* Serialized RDTSC placed immediately after the measured region */
    uint64_t end_cycles = archbench_rdtsc();
#ifdef _WIN32
    LARGE_INTEGER end;
    QueryPerformanceCounter(&end);
    s.elapsed_ns = ((double)(end.QuadPart - t->start.QuadPart) * 1e9) / (double)t->freq.QuadPart;
#else
    struct timespec end;
    clock_gettime(CLOCK_MONOTONIC, &end);
    s.elapsed_ns = (double)(end.tv_sec - t->start.tv_sec) * 1e9 +
                   (double)(end.tv_nsec - t->start.tv_nsec);
#endif
    s.elapsed_cycles = (end_cycles >= t->start_cycles) ? (end_cycles - t->start_cycles) : 0;
    archbench_clobber_memory();
    return s;
}

#endif /* ARCHBENCH_TIMER_H */
