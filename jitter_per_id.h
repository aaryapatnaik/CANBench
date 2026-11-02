#ifndef CANBENCH_JITTER_PER_ID_H
#define CANBENCH_JITTER_PER_ID_H

#include <math.h>
#include <stdint.h>
#include <stdio.h>

/* Fixed-size open-addressing map; no allocation or locking on receive path.
   One producer thread owns every entry. Identifiers include CAN flags. */
#define JITTER_ID_SLOTS 4096u

typedef struct {
    uint32_t can_id;
    uint8_t occupied;
    uint64_t frames;
    uint64_t previous_ns;
    uint64_t min_delta_ns;
    uint64_t max_delta_ns;
    double mean_delta_ns;
    double m2_delta_ns;
} JitterIdStats;

typedef struct {
    JitterIdStats entries[JITTER_ID_SLOTS];
    uint32_t distinct_ids;
    uint64_t untracked_frames;
    uint64_t backwards_timestamps;
} JitterTable;

/* Multiplicative hashing and linear probing, with bounded probe count. */
static inline void jitter_record(JitterTable *table, uint32_t can_id, uint64_t timestamp_ns) {
    uint32_t idx = (can_id * UINT32_C(2654435761)) % JITTER_ID_SLOTS;
    JitterIdStats *entry = NULL;
    for (uint32_t probe = 0; probe < JITTER_ID_SLOTS; ++probe) {
        JitterIdStats *slot = &table->entries[idx];
        if (!slot->occupied) {
            slot->occupied = 1;
            slot->can_id = can_id;
            table->distinct_ids++;
            entry = slot;
            break;
        }
        if (slot->can_id == can_id) {
            entry = slot;
            break;
        }
        idx = (idx + 1u) % JITTER_ID_SLOTS;
    }
    if (!entry) {
        table->untracked_frames++;
        return;
    }

    if (entry->frames != 0) {
        if (timestamp_ns < entry->previous_ns) {
            table->backwards_timestamps++;
        } else {
            uint64_t delta_ns = timestamp_ns - entry->previous_ns;
            uint64_t n = entry->frames; /* Number of gaps after this frame. */
            double x = (double)delta_ns;
            double difference = x - entry->mean_delta_ns;
            entry->mean_delta_ns += difference / (double)n;
            entry->m2_delta_ns += difference * (x - entry->mean_delta_ns);
            if (n == 1 || delta_ns < entry->min_delta_ns)
                entry->min_delta_ns = delta_ns;
            if (delta_ns > entry->max_delta_ns)
                entry->max_delta_ns = delta_ns;
        }
    }
    entry->previous_ns = timestamp_ns;
    entry->frames++;
}

/* Gap statistics are receive-to-receive, not generator timing or CAN wire jitter.
   max deviation is measured relative to the observed mean gap. */
static inline int jitter_export_csv(const JitterTable *table, const char *path) {
    FILE *fp = fopen(path, "w");
    if (!fp) { perror("jitter CSV fopen"); return -1; }
    int error = fprintf(fp,
        "can_id,frames,gaps,mean_gap_us,stddev_gap_us,min_gap_us,max_gap_us,max_dev_from_mean_us\n") < 0;
    for (uint32_t i = 0; i < JITTER_ID_SLOTS && !error; ++i) {
        const JitterIdStats *e = &table->entries[i];
        if (!e->occupied) continue;
        uint64_t gaps = e->frames ? e->frames - 1u : 0u;
        if (!gaps) {
            error = fprintf(fp, "0x%08X,%llu,0,,,,,\n", e->can_id,
                            (unsigned long long)e->frames) < 0;
            continue;
        }
        double mean = e->mean_delta_ns;
        double stddev = sqrt(fmax(0.0, e->m2_delta_ns / (double)gaps));
        double low_dev = fabs(mean - (double)e->min_delta_ns);
        double high_dev = fabs((double)e->max_delta_ns - mean);
        double max_dev = fmax(low_dev, high_dev);
        error = fprintf(fp, "0x%08X,%llu,%llu,%.3f,%.3f,%.3f,%.3f,%.3f\n",
                        e->can_id, (unsigned long long)e->frames,
                        (unsigned long long)gaps, mean / 1000.0, stddev / 1000.0,
                        (double)e->min_delta_ns / 1000.0,
                        (double)e->max_delta_ns / 1000.0, max_dev / 1000.0) < 0;
    }
    if (fclose(fp) != 0) error = 1;
    if (error) { fprintf(stderr, "Failed to write jitter CSV: %s\n", path); return -1; }
    return 0;
}

static inline void jitter_print_summary(const JitterTable *table) {
    printf("Per-ID inter-arrival jitter: %u unique IDs | untracked frames: %llu | "
           "backwards timestamps: %llu\n", table->distinct_ids,
           (unsigned long long)table->untracked_frames,
           (unsigned long long)table->backwards_timestamps);
}

#endif