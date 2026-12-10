#ifndef CANBENCH_CAN_BUS_STATS_H
#define CANBENCH_CAN_BUS_STATS_H

#include <inttypes.h>
#include <linux/can.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <limits.h>

/* Fixed-size producer-owned table; no malloc, locks, or file I/O per frame. */
#define CAN_STATS_SLOTS 8192u

typedef struct {
    uint32_t raw_id;
    uint64_t frames;
    uint64_t estimated_bits;
    unsigned used;
} CanIdStat;

typedef struct {
    CanIdStat entries[CAN_STATS_SLOTS];
    uint64_t total_frames;
    uint64_t total_bits;
    uint64_t error_frames;
    uint64_t untracked_frames;
    uint32_t bitrate;
} CanBusStats;

static inline uint32_t can_stats_hash(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    return x ^ (x >> 16);
}

/* Approximate nominal classic-CAN frame length incl. 3-bit intermission.
   Std base ~47 bits; extended base ~67 bits. Excludes bit stuffing,
   retries, error/overload frames and propagation effects. RTR has no data. */
static inline uint32_t can_stats_frame_bits(uint32_t raw_id, uint8_t dlc) {
    uint32_t data_bits = (raw_id & CAN_RTR_FLAG) ? 0u : 8u * (dlc <= 8u ? dlc : 8u);
    return ((raw_id & CAN_EFF_FLAG) ? 67u : 47u) + data_bits;
}

static inline uint32_t can_stats_parse_bitrate(void) {
    const char *s = getenv("CANBENCH_BITRATE");
    if (!s || !*s) return 500000u;
    errno = 0;
    char *end = NULL;
    unsigned long n = strtoul(s, &end, 10);
    if (errno || end == s || *end != '\0' || n == 0 || n > UINT_MAX) {
        fprintf(stderr, "Invalid CANBENCH_BITRATE (expected positive bits/sec): %s\n", s);
        return 0;
    }
    return (uint32_t)n;
}

/* Producer only; track successfully received CAN data/remote frames.
   Error frames are excluded from estimated bus bits. */
static inline void can_stats_record(CanBusStats *s, uint32_t raw_id, uint8_t dlc) {
    if (raw_id & CAN_ERR_FLAG) { s->error_frames++; return; }
    const uint32_t key = raw_id & (CAN_EFF_FLAG | CAN_RTR_FLAG |
                                    ((raw_id & CAN_EFF_FLAG) ? CAN_EFF_MASK : CAN_SFF_MASK));
    const uint32_t bits = can_stats_frame_bits(key, dlc);
    s->total_frames++;
    s->total_bits += bits;
    uint32_t slot = can_stats_hash(key) & (CAN_STATS_SLOTS - 1u);
    for (uint32_t i = 0; i < CAN_STATS_SLOTS; i++) {
        CanIdStat *e = &s->entries[slot];
        if (!e->used) { e->used = 1u; e->raw_id = key; }
        if (e->raw_id == key) {
            e->frames++;
            e->estimated_bits += bits;
            return;
        }
        slot = (slot + 1u) & (CAN_STATS_SLOTS - 1u);
    }
    s->untracked_frames++;
}

static inline void can_stats_print(const CanBusStats *s, double elapsed_s) {
    double fps = elapsed_s > 0 ? s->total_frames / elapsed_s : 0;
    double util = elapsed_s > 0 && s->bitrate > 0
        ? 100.0 * (double)s->total_bits / (elapsed_s * (double)s->bitrate) : 0;
    printf("CAN traffic: frames=%" PRIu64 " | estimated bits=%" PRIu64
           " | observed rate=%.2f frames/s\n",
           s->total_frames, s->total_bits, fps);
    printf("Estimated classic-CAN bus load at %u bit/s: %.3f%%"
           " (no stuffing/retransmissions; includes idle capture time)\n", s->bitrate, util);
    printf("CAN statistics: error frames=%" PRIu64 " | untracked frames=%" PRIu64 "\n",
           s->error_frames, s->untracked_frames);
}

static inline int can_stats_export_csv(const CanBusStats *s,
                                       double elapsed_s, const char *path) {
    FILE *f = fopen(path, "w");
    if (!f) { perror("CAN stats CSV fopen"); return -1; }
    int bad = fprintf(f, "can_id,frame_type,frames,frequency_hz,estimated_bits,estimated_bus_load_pct\n") < 0;
    for (uint32_t i = 0; i < CAN_STATS_SLOTS && !bad; i++) {
        const CanIdStat *e = &s->entries[i];
        if (!e->used) continue;
        unsigned id = e->raw_id & ((e->raw_id & CAN_EFF_FLAG) ? CAN_EFF_MASK : CAN_SFF_MASK);
        const char *kind = (e->raw_id & CAN_RTR_FLAG) ? "remote" : "data";
        double hz = elapsed_s > 0 ? e->frames / elapsed_s : 0;
        double load = elapsed_s > 0 && s->bitrate > 0
            ? 100.0 * (double)e->estimated_bits / (elapsed_s * (double)s->bitrate) : 0;
        bad = fprintf(f, (e->raw_id & CAN_EFF_FLAG)
                          ? "0x%08X,%s,%" PRIu64 ",%.3f,%" PRIu64 ",%.6f\n"
                          : "0x%03X,%s,%" PRIu64 ",%.3f,%" PRIu64 ",%.6f\n",
                      id, kind, e->frames, hz, e->estimated_bits, load) < 0;
    }
    if (fclose(f) != 0) bad = 1;
    if (bad) fprintf(stderr, "Failed to write CAN stats CSV: %s\n", path);
    return bad ? -1 : 0;
}

#endif