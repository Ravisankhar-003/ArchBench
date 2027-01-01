#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
  #define WIN32_LEAN_AND_MEAN
  #include <windows.h>
#else
  #include <unistd.h>
#endif

#include "stats.h"
#include "timer.h"

/* Disable inlining & IPA cloning so we measure true ABI parameter-passing
 * overhead rather than an inlined or constant-propagated function. */
#if defined(__GNUC__) && !defined(__clang__) && (__GNUC__ >= 8)
  #define NOINLINE __attribute__((noipa))
#elif defined(__GNUC__) || defined(__clang__)
  #define NOINLINE __attribute__((noinline))
#elif defined(_MSC_VER)
  #define NOINLINE __declspec(noinline)
#else
  #define NOINLINE
#endif

#ifndef OPT_LEVEL_STR
  #define OPT_LEVEL_STR "unknown"
#endif

/* ---------- Structs for genuine pass-by-value vs pass-by-pointer ---------- */
typedef struct { uint64_t data[2];   } Struct16;    /* 16 bytes   */
typedef struct { uint64_t data[8];   } Struct64;    /* 64 bytes   */
typedef struct { uint64_t data[32];  } Struct256;   /* 256 bytes  */
typedef struct { uint64_t data[128]; } Struct1K;    /* 1024 bytes */
typedef struct { uint64_t data[512]; } Struct4K;    /* 4096 bytes */

/* ---------- Benchmark targets ---------- */
NOINLINE uint64_t scalar_by_value(uint64_t a, uint64_t b, uint64_t c) {
    return a + b + c;
}

NOINLINE uint64_t scalar_by_ptr(const uint64_t *a, const uint64_t *b, const uint64_t *c) {
    return *a + *b + *c;
}

/* Explicitly demonstrates C array-to-pointer decay: identical ABI to int* */
NOINLINE uint64_t array_bracket_syntax(const uint64_t arr[], size_t len) {
    uint64_t sum = 0;
    for (size_t i = 0; i < len; i++) {
        sum += arr[i];
    }
    return sum;
}

NOINLINE uint64_t array_pointer_syntax(const uint64_t *arr, size_t len) {
    uint64_t sum = 0;
    for (size_t i = 0; i < len; i++) {
        sum += *(arr + i);
    }
    return sum;
}

#define DEFINE_STRUCT_BENCHES(NAME, TYPE, COUNT)                                \
    NOINLINE uint64_t NAME##_by_value(TYPE s) {                                 \
        return s.data[0] + s.data[(COUNT) / 2] + s.data[(COUNT) - 1];           \
    }                                                                           \
    NOINLINE uint64_t NAME##_by_ptr(const TYPE *s) {                            \
        return s->data[0] + s->data[(COUNT) / 2] + s->data[(COUNT) - 1];        \
    }

DEFINE_STRUCT_BENCHES(s16,  Struct16,  2)
DEFINE_STRUCT_BENCHES(s64,  Struct64,  8)
DEFINE_STRUCT_BENCHES(s256, Struct256, 32)
DEFINE_STRUCT_BENCHES(s1k,  Struct1K,  128)
DEFINE_STRUCT_BENCHES(s4k,  Struct4K,  512)

/* ---------- Stack Frame Probe ---------- */
#define MAX_STACK_DEPTH 8

typedef struct {
    int depth;
    uintptr_t addr;
    long long delta_bytes;
} StackFrameInfo;

NOINLINE void probe_stack(int depth, int max_depth, StackFrameInfo *out) {
    volatile uint64_t pad[8];
    pad[0] = (uint64_t)depth;
    uintptr_t my_addr = (uintptr_t)&pad[0];
    out[depth].depth = depth;
    out[depth].addr = my_addr;
    if (depth == 0) {
        out[depth].delta_bytes = 0;
    } else {
        out[depth].delta_bytes = (long long)((intptr_t)my_addr - (intptr_t)out[depth - 1].addr);
    }
    if (depth + 1 < max_depth) {
        probe_stack(depth + 1, max_depth, out);
    }
    archbench_do_not_optimize_u64(pad[0]);
}

/* ---------- Pointer-Chasing Cache Latency Helpers ---------- */
static uint64_t xorshift64(uint64_t *state) {
    uint64_t x = *state;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    *state = x;
    return x;
}

/* Sattolo's algorithm produces a single random Hamiltonian cycle over [0, count-1]
 * so pointer chasing visits every slot with zero prefetcher predictability. */
static void build_random_cycle(uint32_t *next_idx, size_t count, uint64_t seed) {
    for (size_t i = 0; i < count; i++) {
        next_idx[i] = (uint32_t)i;
    }
    uint64_t rng = seed ? seed : 0x9e3779b97f4a7c15ULL;
    for (size_t i = count - 1; i > 0; i--) {
        size_t j = (size_t)(xorshift64(&rng) % i);
        uint32_t tmp = next_idx[i];
        next_idx[i] = next_idx[j];
        next_idx[j] = tmp;
    }
}

static TimerSample run_pointer_chase(const uint32_t *next_idx, size_t hops, const ArchTimer *timer) {
    uint32_t cur = 0;
    for (size_t i = 0; i < (hops < 4096 ? hops : 4096); i++) {
        cur = next_idx[cur];
    }
    archbench_do_not_optimize_u64(cur);

    ArchTimer t = *timer;
    archbench_timer_start(&t);
    for (size_t i = 0; i < hops; i++) {
        cur = next_idx[cur];
    }
    TimerSample s = archbench_timer_stop(&t);
    archbench_do_not_optimize_u64(cur);
    return s;
}

/* ---------- Hardware / OS Metadata ---------- */
static void detect_cpu_brand(char *buf, size_t len) {
    if (len == 0) return;
    snprintf(buf, len, "Unknown CPU");
#if defined(__x86_64__) || defined(_M_X64)
    char raw[49];
    memset(raw, 0, sizeof(raw));
    unsigned int regs[4] = {0, 0, 0, 0};
  #if defined(_MSC_VER)
    __cpuid((int *)regs, (int)0x80000000U);
    if (regs[0] >= 0x80000004U) {
        for (unsigned int leaf = 0; leaf < 3; leaf++) {
            __cpuid((int *)regs, (int)(0x80000002U + leaf));
            memcpy(raw + leaf * 16, regs, 16);
        }
    }
  #elif defined(__GNUC__) || defined(__clang__)
    unsigned int eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x80000000U));
    if (eax >= 0x80000004U) {
        for (unsigned int leaf = 0; leaf < 3; leaf++) {
            __asm__ volatile("cpuid" : "=a"(regs[0]), "=b"(regs[1]), "=c"(regs[2]), "=d"(regs[3]) : "a"(0x80000002U + leaf));
            memcpy(raw + leaf * 16, regs, 16);
        }
    }
  #endif
    if (raw[0] != '\0') {
        const char *start = raw;
        while (*start == ' ' || *start == '\t') start++;
        size_t n = 0;
        while (start[n] != '\0' && n + 1 < len) {
            unsigned char ch = (unsigned char)start[n];
            /* Strip control chars and escape-sensitive characters for safe JSON output */
            buf[n] = (ch < 0x20 || ch == '"' || ch == '\\') ? ' ' : (char)ch;
            n++;
        }
        while (n > 0 && (buf[n - 1] == ' ' || buf[n - 1] == '\t')) n--;
        buf[n] = '\0';
    }
#endif
}

static void detect_system_info(char *os_buf, size_t os_len,
                               char *arch_buf, size_t arch_len,
                               int *logical_cores,
                               char *compiler_buf, size_t comp_len,
                               char *cpu_buf, size_t cpu_len) {
    detect_cpu_brand(cpu_buf, cpu_len);
#ifdef _WIN32
    snprintf(os_buf, os_len, "Windows");
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    *logical_cores = (int)si.dwNumberOfProcessors;
#else
    snprintf(os_buf, os_len, "POSIX");
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    *logical_cores = (n > 0) ? (int)n : 1;
#endif

#if defined(__x86_64__) || defined(_M_X64)
    snprintf(arch_buf, arch_len, "x86_64");
#elif defined(__aarch64__) || defined(_M_ARM64)
    snprintf(arch_buf, arch_len, "arm64");
#else
    snprintf(arch_buf, arch_len, "unknown");
#endif

#if defined(__clang__)
    snprintf(compiler_buf, comp_len, "Clang %d.%d.%d", __clang_major__, __clang_minor__, __clang_patchlevel__);
#elif defined(__GNUC__)
    snprintf(compiler_buf, comp_len, "GCC %d.%d.%d", __GNUC__, __GNUC_MINOR__, __GNUC_PATCHLEVEL__);
#elif defined(_MSC_VER)
    snprintf(compiler_buf, comp_len, "MSVC %d", _MSC_VER);
#else
    snprintf(compiler_buf, comp_len, "Unknown");
#endif
}

typedef struct {
    const char *name;
    const char *category;
    const char *detail;
    size_t size_bytes;
    StatsSummary ns_per_op;
    StatsSummary cycles_per_op;
} BenchResult;

static void print_stats_json(FILE *fp, const StatsSummary *s) {
    fprintf(fp,
            "{\"mean\":%.4f,\"median\":%.4f,\"stddev\":%.4f,\"min\":%.4f,\"max\":%.4f,\"p95\":%.4f,\"cv_pct\":%.2f,\"ci95\":%.4f,\"n\":%zu}",
            s->mean, s->median, s->stddev, s->min, s->max, s->p95, s->cv_pct, s->ci95, s->n);
}

typedef struct {
    int trials;
    size_t iterations;
    int quick;
    int pin_core;     /* >= 0 pins thread to logical core N; -1 disables pinning */
    const char *out_path;
    const char *csv_path;
    uint64_t theory_ic;
    double theory_cpi;
    double theory_ghz;
} Config;

static void print_usage(const char *prog) {
    fprintf(stderr,
            "Usage: %s [options]\n"
            "  --trials N        Number of timed trials per benchmark (default: 15)\n"
            "  --iters N         Base loop iterations per trial (default: 2000000)\n"
            "  --quick           Fast run suitable for CI/smoke tests\n"
            "  --pin-core N      Pin benchmark thread to logical core N (default: 0 on Windows)\n"
            "  --no-pin          Disable thread CPU affinity pinning\n"
            "  --out FILE        Write JSON report to FILE\n"
            "  --csv FILE        Write summary CSV to FILE\n"
            "  --ic N            Instruction count for Iron Law model (default: 100000000)\n"
            "  --cpi F           CPI for Iron Law model (default: 1.0)\n"
            "  --ghz F           Clock frequency in GHz for Iron Law model (default: 3.5)\n"
            "  --help            Show this help message\n",
            prog);
}

static int parse_args(int argc, char **argv, Config *cfg) {
    cfg->trials = 15;
    cfg->iterations = 2000000;
    cfg->quick = 0;
#ifdef _WIN32
    cfg->pin_core = 0;
#else
    cfg->pin_core = -1;
#endif
    cfg->out_path = NULL;
    cfg->csv_path = NULL;
    cfg->theory_ic = 100000000ULL;
    cfg->theory_cpi = 1.0;
    cfg->theory_ghz = 3.5;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--help") == 0) {
            print_usage(argv[0]);
            return 1;
        } else if (strcmp(argv[i], "--quick") == 0) {
            cfg->quick = 1;
            cfg->trials = 5;
            cfg->iterations = 250000;
        } else if (strcmp(argv[i], "--pin-core") == 0 && i + 1 < argc) {
            cfg->pin_core = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--no-pin") == 0) {
            cfg->pin_core = -1;
        } else if (strcmp(argv[i], "--trials") == 0 && i + 1 < argc) {
            cfg->trials = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--iters") == 0 && i + 1 < argc) {
            cfg->iterations = (size_t)strtoull(argv[++i], NULL, 10);
        } else if (strcmp(argv[i], "--out") == 0 && i + 1 < argc) {
            cfg->out_path = argv[++i];
        } else if (strcmp(argv[i], "--csv") == 0 && i + 1 < argc) {
            cfg->csv_path = argv[++i];
        } else if (strcmp(argv[i], "--ic") == 0 && i + 1 < argc) {
            cfg->theory_ic = (uint64_t)strtoull(argv[++i], NULL, 10);
        } else if (strcmp(argv[i], "--cpi") == 0 && i + 1 < argc) {
            cfg->theory_cpi = atof(argv[++i]);
        } else if (strcmp(argv[i], "--ghz") == 0 && i + 1 < argc) {
            cfg->theory_ghz = atof(argv[++i]);
        } else {
            fprintf(stderr, "Unknown argument: %s\n", argv[i]);
            print_usage(argv[0]);
            return -1;
        }
    }

    if (cfg->trials < 1) cfg->trials = 1;
    if (cfg->trials > 1000) cfg->trials = 1000;
    if (cfg->iterations < 1000) cfg->iterations = 1000;
    if (cfg->iterations > 100000000ULL) cfg->iterations = 100000000ULL;
    if (cfg->theory_ghz <= 0.0) cfg->theory_ghz = 3.5;
    if (cfg->theory_cpi <= 0.0) cfg->theory_cpi = 1.0;
    return 0;
}

#define RUN_CALL_BENCH(OUT_PTR, NAME, CAT, DETAIL, SZ, ITERS, TRIALS, TIMER, CALL_EXPR) \
    do {                                                                                    \
        BenchResult *_res = (OUT_PTR);                                                      \
        double *ns_arr = (double *)malloc((size_t)(TRIALS) * sizeof(double));               \
        double *cy_arr = (double *)malloc((size_t)(TRIALS) * sizeof(double));               \
        if (!ns_arr || !cy_arr) {                                                           \
            fprintf(stderr, "Allocation failed for benchmark %s\n", (NAME));                \
            free(ns_arr);                                                                   \
            free(cy_arr);                                                                   \
            exit(1);                                                                        \
        }                                                                                   \
        uint64_t sink = 0;                                                                  \
        for (size_t _i = 0; _i < ((ITERS) / 10 + 1); _i++) {                                \
            sink += (CALL_EXPR);                                                            \
        }                                                                                   \
        archbench_do_not_optimize_u64(sink);                                                \
        for (int _t = 0; _t < (TRIALS); _t++) {                                             \
            uint64_t acc = 0;                                                               \
            ArchTimer _tm = (TIMER);                                                        \
            archbench_timer_start(&_tm);                                                    \
            for (size_t _i = 0; _i < (ITERS); _i++) {                                       \
                acc += (CALL_EXPR);                                                         \
            }                                                                               \
            TimerSample _s = archbench_timer_stop(&_tm);                                    \
            archbench_do_not_optimize_u64(acc);                                             \
            ns_arr[_t] = _s.elapsed_ns / (double)(ITERS);                                   \
            cy_arr[_t] = (double)_s.elapsed_cycles / (double)(ITERS);                       \
        }                                                                                   \
        _res->name = (NAME);                                                                \
        _res->category = (CAT);                                                             \
        _res->detail = (DETAIL);                                                            \
        _res->size_bytes = (SZ);                                                            \
        _res->ns_per_op = archbench_compute_stats(ns_arr, (size_t)(TRIALS));                \
        _res->cycles_per_op = archbench_compute_stats(cy_arr, (size_t)(TRIALS));            \
        free(ns_arr);                                                                       \
        free(cy_arr);                                                                       \
    } while (0)

int main(int argc, char **argv) {
    Config cfg;
    int rc = parse_args(argc, argv, &cfg);
    if (rc != 0) {
        return rc > 0 ? 0 : 1;
    }

    ArchTimer timer;
    archbench_timer_init(&timer);

    char os_name[32], arch_name[32], compiler_name[64], cpu_model[64];
    int logical_cores = 1;
    detect_system_info(os_name, sizeof(os_name),
                       arch_name, sizeof(arch_name),
                       &logical_cores,
                       compiler_name, sizeof(compiler_name),
                       cpu_model, sizeof(cpu_model));

    int pinned_core = -1;
#ifdef _WIN32
    if (cfg.pin_core >= 0 && cfg.pin_core < logical_cores && cfg.pin_core < 64) {
        DWORD_PTR mask = (DWORD_PTR)1ULL << cfg.pin_core;
        if (SetThreadAffinityMask(GetCurrentThread(), mask) != 0) {
            pinned_core = cfg.pin_core;
        }
    }
#endif

    printf("=== ArchBench v2.0 — Computer Architecture Microbenchmark ===\n");
    printf("CPU: %s\n", cpu_model);
    printf("Compiler: %s | Opt: %s | OS: %s | Arch: %s | Cores: %d | Pinned: %d\n",
           compiler_name, OPT_LEVEL_STR, os_name, arch_name, logical_cores, pinned_core);
    printf("Trials: %d | Base iterations: %zu | Quick: %s\n\n",
           cfg.trials, cfg.iterations, cfg.quick ? "yes" : "no");

    uint64_t a = 17, b = 42, c = 99;
    volatile uint64_t va = a, vb = b, vc = c;
    a = va; b = vb; c = vc;

    enum { ARR_LEN = 64 };
    uint64_t arr[ARR_LEN];
    for (size_t i = 0; i < ARR_LEN; i++) arr[i] = (uint64_t)(i + 1) * 3ULL;

    Struct16 st16;
    Struct64 st64;
    Struct256 st256;
    Struct1K st1k;
    Struct4K st4k;
    for (size_t i = 0; i < 2; i++)   st16.data[i]  = i + 1;
    for (size_t i = 0; i < 8; i++)   st64.data[i]  = i + 1;
    for (size_t i = 0; i < 32; i++)  st256.data[i] = i + 1;
    for (size_t i = 0; i < 128; i++) st1k.data[i]  = i + 1;
    for (size_t i = 0; i < 512; i++) st4k.data[i]  = i + 1;

    size_t iters_scalar = cfg.iterations;
    size_t iters_array  = cfg.iterations / 8;
    size_t iters_s_sm   = cfg.iterations;
    size_t iters_s_lg   = cfg.iterations / 4;
    if (iters_array < 10000) iters_array = 10000;
    if (iters_s_lg < 10000)  iters_s_lg = 10000;

    BenchResult results[14];
    size_t rcount = 0;

    RUN_CALL_BENCH(&results[rcount++], "scalar_by_value", "scalar",
                   "3x uint64_t passed in registers", 24, iters_scalar, cfg.trials, timer,
                   scalar_by_value(a, b, c));
    RUN_CALL_BENCH(&results[rcount++], "scalar_by_ptr", "scalar",
                   "3x const uint64_t* dereferenced", 24, iters_scalar, cfg.trials, timer,
                   scalar_by_ptr(&a, &b, &c));

    RUN_CALL_BENCH(&results[rcount++], "array_bracket_param", "array_decay",
                   "int arr[] (decays to pointer in C)", sizeof(arr), iters_array, cfg.trials, timer,
                   array_bracket_syntax(arr, ARR_LEN));
    RUN_CALL_BENCH(&results[rcount++], "array_pointer_param", "array_decay",
                   "int *arr (explicit pointer)", sizeof(arr), iters_array, cfg.trials, timer,
                   array_pointer_syntax(arr, ARR_LEN));

    RUN_CALL_BENCH(&results[rcount++], "struct_16B_value", "struct",
                   "True pass-by-value (16 B)", sizeof(st16), iters_s_sm, cfg.trials, timer,
                   s16_by_value(st16));
    RUN_CALL_BENCH(&results[rcount++], "struct_16B_ptr", "struct",
                   "Pass-by-const-pointer (16 B)", sizeof(st16), iters_s_sm, cfg.trials, timer,
                   s16_by_ptr(&st16));

    RUN_CALL_BENCH(&results[rcount++], "struct_64B_value", "struct",
                   "True pass-by-value (64 B = 1 cache line)", sizeof(st64), iters_s_sm, cfg.trials, timer,
                   s64_by_value(st64));
    RUN_CALL_BENCH(&results[rcount++], "struct_64B_ptr", "struct",
                   "Pass-by-const-pointer (64 B)", sizeof(st64), iters_s_sm, cfg.trials, timer,
                   s64_by_ptr(&st64));

    RUN_CALL_BENCH(&results[rcount++], "struct_256B_value", "struct",
                   "True pass-by-value (256 B)", sizeof(st256), iters_s_sm, cfg.trials, timer,
                   s256_by_value(st256));
    RUN_CALL_BENCH(&results[rcount++], "struct_256B_ptr", "struct",
                   "Pass-by-const-pointer (256 B)", sizeof(st256), iters_s_sm, cfg.trials, timer,
                   s256_by_ptr(&st256));

    RUN_CALL_BENCH(&results[rcount++], "struct_1KB_value", "struct",
                   "True pass-by-value (1024 B)", sizeof(st1k), iters_s_lg, cfg.trials, timer,
                   s1k_by_value(st1k));
    RUN_CALL_BENCH(&results[rcount++], "struct_1KB_ptr", "struct",
                   "Pass-by-const-pointer (1024 B)", sizeof(st1k), iters_s_lg, cfg.trials, timer,
                   s1k_by_ptr(&st1k));

    RUN_CALL_BENCH(&results[rcount++], "struct_4KB_value", "struct",
                   "True pass-by-value (4096 B = 1 page)", sizeof(st4k), iters_s_lg, cfg.trials, timer,
                   s4k_by_value(st4k));
    RUN_CALL_BENCH(&results[rcount++], "struct_4KB_ptr", "struct",
                   "Pass-by-const-pointer (4096 B)", sizeof(st4k), iters_s_lg, cfg.trials, timer,
                   s4k_by_ptr(&st4k));

    printf("--- Calling Convention & ABI Benchmarks (median ns/op) ---\n");
    printf("%-24s %10s %10s %10s %10s\n", "Benchmark", "Median ns", "Mean ns", "CV%", "Cyc/op");
    for (size_t i = 0; i < rcount; i++) {
        printf("%-24s %10.2f %10.2f %9.2f%% %10.2f\n",
               results[i].name,
               results[i].ns_per_op.median,
               results[i].ns_per_op.mean,
               results[i].ns_per_op.cv_pct,
               results[i].cycles_per_op.median);
    }

    const size_t full_sizes_kb[] = { 4, 8, 16, 32, 64, 128, 256, 512, 1024, 2048, 4096, 8192, 16384, 32768 };
    const size_t quick_sizes_kb[] = { 4, 16, 32, 64, 256, 1024, 4096, 16384 };
    const size_t *sizes_kb = cfg.quick ? quick_sizes_kb : full_sizes_kb;
    size_t num_sizes = cfg.quick ? (sizeof(quick_sizes_kb) / sizeof(quick_sizes_kb[0]))
                                 : (sizeof(full_sizes_kb) / sizeof(full_sizes_kb[0]));

    double *cache_lat_median = (double *)calloc(num_sizes, sizeof(double));
    double *cache_lat_min    = (double *)calloc(num_sizes, sizeof(double));
    double *cache_lat_max    = (double *)calloc(num_sizes, sizeof(double));
    double *cache_cyc_median = (double *)calloc(num_sizes, sizeof(double));

    printf("\n--- Cache Hierarchy Latency Sweep (Random Pointer Chase) ---\n");
    printf("%-12s %14s %12s %12s\n", "Working Set", "Median ns/hop", "Min ns/hop", "Median cyc");

    int chase_trials = cfg.quick ? 3 : 5;
    size_t chase_hops = cfg.quick ? 200000 : 1000000;

    for (size_t s = 0; s < num_sizes; s++) {
        size_t bytes = sizes_kb[s] * 1024ULL;
        size_t count = bytes / sizeof(uint32_t);
        uint32_t *buf = (uint32_t *)malloc(count * sizeof(uint32_t));
        if (!buf) {
            fprintf(stderr, "Allocation failed for %zu KB\n", sizes_kb[s]);
            continue;
        }
        build_random_cycle(buf, count, 0x12345678ULL + (uint64_t)s * 97ULL);

        double *ts = (double *)malloc((size_t)chase_trials * sizeof(double));
        double *cs = (double *)malloc((size_t)chase_trials * sizeof(double));
        if (!ts || !cs) {
            fprintf(stderr, "Allocation failed for cache trial buffers\n");
            free(ts);
            free(cs);
            free(buf);
            continue;
        }
        for (int t = 0; t < chase_trials; t++) {
            TimerSample sm = run_pointer_chase(buf, chase_hops, &timer);
            ts[t] = sm.elapsed_ns / (double)chase_hops;
            cs[t] = (double)sm.elapsed_cycles / (double)chase_hops;
        }
        StatsSummary st = archbench_compute_stats(ts, (size_t)chase_trials);
        StatsSummary sc = archbench_compute_stats(cs, (size_t)chase_trials);
        cache_lat_median[s] = st.median;
        cache_lat_min[s] = st.min;
        cache_lat_max[s] = st.max;
        cache_cyc_median[s] = sc.median;
        printf("%8zu KB %14.2f %12.2f %12.1f\n", sizes_kb[s], st.median, st.min, sc.median);
        free(ts);
        free(cs);
        free(buf);
    }

    const size_t strides[] = { 1, 2, 4, 8, 16, 32, 64, 128 };
    const size_t num_strides = sizeof(strides) / sizeof(strides[0]);
    size_t stride_buf_bytes = (cfg.quick ? 16ULL : 32ULL) * 1024ULL * 1024ULL;
    size_t stride_count = stride_buf_bytes / sizeof(uint32_t);
    uint32_t *stride_buf = (uint32_t *)malloc(stride_count * sizeof(uint32_t));
    double stride_ns[8] = {0};
    double stride_bw_gbs[8] = {0};

    printf("\n--- Spatial Locality & Stride Sweep (%zu MB Buffer) ---\n",
           stride_buf_bytes / (1024ULL * 1024ULL));
    printf("%-12s %12s %12s %14s\n", "Stride (el)", "Stride (B)", "ns/access", "Eff. BW (GB/s)");

    if (stride_buf) {
        for (size_t i = 0; i < stride_count; i++) stride_buf[i] = (uint32_t)(i & 255);
        for (size_t k = 0; k < num_strides; k++) {
            size_t st = strides[k];
            size_t accesses = (stride_count + st - 1) / st;
            uint64_t sum = 0;
            for (size_t i = 0; i < stride_count; i += st) sum += stride_buf[i];
            archbench_do_not_optimize_u64(sum);

            int reps = cfg.quick ? 3 : 5;
            double *ts = (double *)malloc((size_t)reps * sizeof(double));
            if (!ts) {
                fprintf(stderr, "Allocation failed for stride trial buffer\n");
                continue;
            }
            for (int r = 0; r < reps; r++) {
                uint64_t acc = 0;
                ArchTimer tm = timer;
                archbench_timer_start(&tm);
                for (size_t i = 0; i < stride_count; i += st) {
                    acc += stride_buf[i];
                }
                TimerSample sm = archbench_timer_stop(&tm);
                archbench_do_not_optimize_u64(acc);
                ts[r] = sm.elapsed_ns / (double)(accesses > 0 ? accesses : 1);
            }
            StatsSummary ss = archbench_compute_stats(ts, (size_t)reps);
            stride_ns[k] = ss.median;
            stride_bw_gbs[k] = (ss.median > 0.0) ? ((double)sizeof(uint32_t) / ss.median) : 0.0;
            printf("%-12zu %-12zu %12.2f %14.2f\n",
                   st, st * sizeof(uint32_t), stride_ns[k], stride_bw_gbs[k]);
            free(ts);
        }
        free(stride_buf);
    }

    StackFrameInfo frames[MAX_STACK_DEPTH];
    probe_stack(0, MAX_STACK_DEPTH, frames);
    printf("\n--- Call Stack Growth Probe ---\n");
    for (int d = 0; d < MAX_STACK_DEPTH; d++) {
        printf("Depth %d: 0x%016" PRIxPTR " (delta: %+lld bytes)\n",
               frames[d].depth, frames[d].addr, frames[d].delta_bytes);
    }
    const char *stack_dir = (frames[1].delta_bytes < 0) ? "downward" : "upward";
    long long avg_frame_size = 0;
    for (int d = 1; d < MAX_STACK_DEPTH; d++) {
        long long abs_d = frames[d].delta_bytes < 0 ? -frames[d].delta_bytes : frames[d].delta_bytes;
        avg_frame_size += abs_d;
    }
    avg_frame_size /= (MAX_STACK_DEPTH - 1);

    double clock_hz = cfg.theory_ghz * 1e9;
    double theory_sec = ((double)cfg.theory_ic * cfg.theory_cpi) / clock_hz;
    double theory_ms = theory_sec * 1000.0;
    printf("\n--- CPU Performance Equation (Iron Law) ---\n");
    printf("IC = %" PRIu64 ", CPI = %.2f, Clock = %.2f GHz => %.4f ms\n",
           cfg.theory_ic, cfg.theory_cpi, cfg.theory_ghz, theory_ms);

    if (cfg.out_path) {
        FILE *fp = fopen(cfg.out_path, "w");
        if (!fp) {
            fprintf(stderr, "Error: cannot open %s for writing\n", cfg.out_path);
        } else {
            fprintf(fp, "{\n");
            fprintf(fp, "  \"meta\": {\n");
            fprintf(fp, "    \"project\": \"ArchBench v2.0\",\n");
            fprintf(fp, "    \"cpu_model\": \"%s\",\n", cpu_model);
            fprintf(fp, "    \"opt_level\": \"%s\",\n", OPT_LEVEL_STR);
            fprintf(fp, "    \"compiler\": \"%s\",\n", compiler_name);
            fprintf(fp, "    \"os\": \"%s\",\n", os_name);
            fprintf(fp, "    \"arch\": \"%s\",\n", arch_name);
            fprintf(fp, "    \"logical_cores\": %d,\n", logical_cores);
            fprintf(fp, "    \"pinned_core\": %d,\n", pinned_core);
            fprintf(fp, "    \"rdtsc_enabled\": %s,\n", ARCHBENCH_HAS_RDTSC ? "true" : "false");
            fprintf(fp, "    \"trials\": %d,\n", cfg.trials);
            fprintf(fp, "    \"base_iterations\": %zu,\n", cfg.iterations);
            fprintf(fp, "    \"quick_mode\": %s\n", cfg.quick ? "true" : "false");
            fprintf(fp, "  },\n");

            fprintf(fp, "  \"calling_conventions\": [\n");
            for (size_t i = 0; i < rcount; i++) {
                fprintf(fp, "    {\"name\":\"%s\",\"category\":\"%s\",\"detail\":\"%s\",\"size_bytes\":%zu,\"ns_per_op\":",
                        results[i].name, results[i].category, results[i].detail, results[i].size_bytes);
                print_stats_json(fp, &results[i].ns_per_op);
                fprintf(fp, ",\"cycles_per_op\":");
                print_stats_json(fp, &results[i].cycles_per_op);
                fprintf(fp, "}%s\n", (i + 1 < rcount) ? "," : "");
            }
            fprintf(fp, "  ],\n");

            fprintf(fp, "  \"cache_latency\": [\n");
            for (size_t s = 0; s < num_sizes; s++) {
                fprintf(fp, "    {\"size_kb\":%zu,\"median_ns\":%.4f,\"min_ns\":%.4f,\"max_ns\":%.4f,\"median_cycles\":%.2f}%s\n",
                        sizes_kb[s], cache_lat_median[s], cache_lat_min[s], cache_lat_max[s],
                        cache_cyc_median[s], (s + 1 < num_sizes) ? "," : "");
            }
            fprintf(fp, "  ],\n");

            fprintf(fp, "  \"stride_sweep\": [\n");
            for (size_t k = 0; k < num_strides; k++) {
                fprintf(fp, "    {\"stride_elements\":%zu,\"stride_bytes\":%zu,\"median_ns\":%.4f,\"effective_bw_gbs\":%.4f}%s\n",
                        strides[k], strides[k] * sizeof(uint32_t), stride_ns[k], stride_bw_gbs[k],
                        (k + 1 < num_strides) ? "," : "");
            }
            fprintf(fp, "  ],\n");

            fprintf(fp, "  \"stack_probe\": {\n");
            fprintf(fp, "    \"direction\": \"%s\",\n", stack_dir);
            fprintf(fp, "    \"avg_frame_bytes\": %lld,\n", avg_frame_size);
            fprintf(fp, "    \"frames\": [\n");
            for (int d = 0; d < MAX_STACK_DEPTH; d++) {
                fprintf(fp, "      {\"depth\":%d,\"address\":\"0x%016" PRIxPTR "\",\"delta_bytes\":%lld}%s\n",
                        frames[d].depth, frames[d].addr, frames[d].delta_bytes,
                        (d + 1 < MAX_STACK_DEPTH) ? "," : "");
            }
            fprintf(fp, "    ]\n");
            fprintf(fp, "  },\n");

            fprintf(fp, "  \"iron_law\": {\"instruction_count\":%" PRIu64 ",\"cpi\":%.4f,\"clock_ghz\":%.4f,\"theoretical_ms\":%.6f}\n",
                    cfg.theory_ic, cfg.theory_cpi, cfg.theory_ghz, theory_ms);
            fprintf(fp, "}\n");
            fclose(fp);
            printf("\nJSON report saved to %s\n", cfg.out_path);
        }
    }

    if (cfg.csv_path) {
        FILE *fp = fopen(cfg.csv_path, "w");
        if (!fp) {
            fprintf(stderr, "Error: cannot open %s for writing\n", cfg.csv_path);
        } else {
            fprintf(fp, "opt_level,category,name,size_bytes,median_ns,mean_ns,stddev_ns,min_ns,max_ns,p95_ns,cv_pct,median_cycles\n");
            for (size_t i = 0; i < rcount; i++) {
                fprintf(fp, "%s,%s,%s,%zu,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.2f,%.4f\n",
                        OPT_LEVEL_STR, results[i].category, results[i].name, results[i].size_bytes,
                        results[i].ns_per_op.median, results[i].ns_per_op.mean,
                        results[i].ns_per_op.stddev, results[i].ns_per_op.min,
                        results[i].ns_per_op.max, results[i].ns_per_op.p95,
                        results[i].ns_per_op.cv_pct, results[i].cycles_per_op.median);
            }
            fclose(fp);
            printf("CSV summary saved to %s\n", cfg.csv_path);
        }
    }

    free(cache_lat_median);
    free(cache_lat_min);
    free(cache_lat_max);
    free(cache_cyc_median);
    return 0;
}
