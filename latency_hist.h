
#ifndef CANBENCH_LATENCY_H
#define CANBENCH_LATENCY_H

#include <stdint.h>
#include <stdio.h>

/* Fixed memory: 65,536 one-microsecond buckets, plus an overflow bucket.
   Each bucket stores a count, not individual samples. */
#define LATENCY_BUCKETS 65536u

typedef struct {
    uint64_t buckets[LATENCY_BUCKETS + 1u];
    uint64_t samples;
    uint64_t max_ns;
} LatencyHistogram;

/* Called only by the consumer; no locks or atomics are necessary. */
static inline void latency_record(LatencyHistogram *hist, uint64_t start_ns,
                                  uint64_t end_ns) {
    uint64_t delta = end_ns >= start_ns ? end_ns - start_ns : 0;
    uint64_t bucket = delta / 1000u;
    if (bucket >= LATENCY_BUCKETS) bucket = LATENCY_BUCKETS;
    hist->buckets[bucket]++;
    hist->samples++;
    if (delta > hist->max_ns) hist->max_ns = delta;
}

/* Return the inclusive upper bound of a percentile's microsecond bucket.
   Overflow is censored: its percentile is known only to be >= 65536 us. */
static inline void latency_print_percentile(const LatencyHistogram *hist,
                                             const char *label, unsigned pct) {
    printf("%s=", label);
    if (hist->samples == 0) { printf("n/a"); return; }
    uint64_t rank = (hist->samples / 100u) * pct
                  + ((hist->samples % 100u) * pct + 99u) / 100u;
    uint64_t total = 0;
    for (uint32_t i = 0; i <= LATENCY_BUCKETS; ++i) {
        total += hist->buckets[i];
        if (total >= rank) {
            if (i == LATENCY_BUCKETS) printf(">=65536 us");
            else printf("<%u us", i + 1u);
            return;
        }
    }
    printf("n/a");
}

static inline void latency_print_summary(const LatencyHistogram *hist) {
    printf("Latency (recvmsg -> fwrite return, bucket upper bounds): ");
    latency_print_percentile(hist, "p50", 50);
    printf(" | ");
    latency_print_percentile(hist, "p95", 95);
    printf(" | ");
    latency_print_percentile(hist, "p99", 99);
    if (hist->samples)
        printf(" | max=%.3f us | samples=%llu\n",
               (double)hist->max_ns / 1000.0,
               (unsigned long long)hist->samples);
    else printf(" | max=n/a | samples=0\n");
}

/* Export only populated buckets to keep files small. The overflow row
   covers all latencies >= 65536 us; it has no finite upper bound. */
static inline int latency_export_csv(const LatencyHistogram *hist,
                                     const char *path) {
    FILE *fp = fopen(path, "w");
    if (!fp) { perror("latency CSV fopen"); return -1; }
    int error = fprintf(fp, "lower_us,upper_us,count\n") < 0;
    for (uint32_t i = 0; i < LATENCY_BUCKETS && !error; ++i) {
        if (hist->buckets[i] != 0)
            error = fprintf(fp, "%u,%u,%llu\n", i, i + 1u,
                            (unsigned long long)hist->buckets[i]) < 0;
    }
    if (!error && hist->buckets[LATENCY_BUCKETS] != 0)
        error = fprintf(fp, "65536,inf,%llu\n",
                        (unsigned long long)hist->buckets[LATENCY_BUCKETS]) < 0;
    if (fclose(fp) != 0) error = 1;
    if (error) { fprintf(stderr, "Failed to write latency CSV: %s\n", path); return -1; }
    return 0;
}

#endif