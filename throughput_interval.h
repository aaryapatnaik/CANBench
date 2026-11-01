#ifndef CANBENCH_THROUGHPUT_INTERVAL_H
#define CANBENCH_THROUGHPUT_INTERVAL_H

#include <stdint.h>
#include <stdio.h>

/* Fixed storage: one-second intervals, up to 24 hours. */
#define THROUGHPUT_SECONDS 86400u
#define THROUGHPUT_NS_PER_SECOND 1000000000ULL

typedef struct {
    uint64_t start_ns;
    uint64_t frames[THROUGHPUT_SECONDS];
    uint64_t out_of_range;
} ThroughputIntervals;

/* Called by the consumer only, after successful fwrite(). */
static inline void throughput_record(ThroughputIntervals *samples,
                                     uint64_t write_ns) {
    uint64_t elapsed = write_ns >= samples->start_ns
                     ? write_ns - samples->start_ns : 0;
    uint64_t index = elapsed / THROUGHPUT_NS_PER_SECOND;
    if (index < THROUGHPUT_SECONDS) samples->frames[index]++;
    else samples->out_of_range++;
}

/* Called only after both threads have joined; includes idle intervals. */
static inline int throughput_export_csv(const ThroughputIntervals *samples,
                                        uint64_t end_ns, const char *path) {
    FILE *fp = fopen(path, "w");
    if (!fp) { perror("throughput CSV fopen"); return -1; }
    int failed = fprintf(fp, "start_s,end_s,frames,frames_per_s\n") < 0;
    uint64_t elapsed_ns = end_ns > samples->start_ns
                        ? end_ns - samples->start_ns : 0;
    uint64_t full_bins = elapsed_ns / THROUGHPUT_NS_PER_SECOND;
    uint64_t remainder_ns = elapsed_ns % THROUGHPUT_NS_PER_SECOND;
    uint64_t n = full_bins + (remainder_ns != 0);
    if (n > THROUGHPUT_SECONDS) n = THROUGHPUT_SECONDS;
    for (uint64_t i = 0; i < n && !failed; ++i) {
        double end_s = (double)(i + 1);
        double duration_s = 1.0;
        if (i == full_bins && remainder_ns != 0) {
            duration_s = (double)remainder_ns / 1e9;
            end_s = (double)i + duration_s;
        }
        failed = fprintf(fp, "%.9f,%.9f,%llu,%.3f\n",
                         (double)i, end_s,
                         (unsigned long long)samples->frames[i],
                         (double)samples->frames[i] / duration_s) < 0;
    }
    if (fclose(fp) != 0) failed = 1;
    if (samples->out_of_range || full_bins >= THROUGHPUT_SECONDS)
        fprintf(stderr, "WARNING: throughput CSV capped at 24 hours; "
                        "%llu frames outside range\n",
                (unsigned long long)samples->out_of_range);
    if (failed) fprintf(stderr, "Failed to write throughput CSV: %s\n", path);
    return failed ? -1 : 0;
}

#endif