#ifndef CANBENCH_DEAD_NODE_H
#define CANBENCH_DEAD_NODE_H

#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <linux/can.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Producer-owned; every monitored ID must be explicitly configured. */
#define DEAD_NODE_MAX 32u

typedef struct {
    uint32_t can_id; /* standard 11-bit ID */
    uint64_t expected_ns;
    uint64_t last_seen_ns;
    uint64_t silence_events;
    uint64_t recoveries;
    uint64_t frames;
    int seen;
    int silent;
} DeadNode;

typedef struct {
    DeadNode nodes[DEAD_NODE_MAX];
    unsigned count;
    unsigned multiplier;
} DeadNodeTable;

/* Example: CANBENCH_DEAD_NODES=123:10,456:20 (hex ID, period in ms)
   Optional: CANBENCH_DEAD_MULTIPLIER=3 (default 3). */
static inline int dead_node_init(DeadNodeTable *table) {
    table->multiplier = 3;
    const char *m = getenv("CANBENCH_DEAD_MULTIPLIER");
    if (m && *m) {
        char *end;
        errno = 0;
        unsigned long value = strtoul(m, &end, 10);
        if (errno || end == m || *end || value < 2 || value > 1000) {
            fprintf(stderr, "Invalid CANBENCH_DEAD_MULTIPLIER (2..1000)\n");
            return -1;
        }
        table->multiplier = (unsigned)value;
    }

    const char *config = getenv("CANBENCH_DEAD_NODES");
    if (!config || !*config) return 0; /* detector disabled */
    const char *p = config;
    while (*p) {
        if (table->count == DEAD_NODE_MAX) {
            fprintf(stderr, "Too many monitored CAN IDs (max %u)\n", DEAD_NODE_MAX);
            return -1;
        }
        char *end;
        errno = 0;
        unsigned long id = strtoul(p, &end, 16);
        if (errno || end == p || *end != ':' || id > CAN_SFF_MASK) goto invalid;
        p = end + 1;
        errno = 0;
        unsigned long period_ms = strtoul(p, &end, 10);
        if (errno || end == p || period_ms == 0 ||
            period_ms > UINT64_MAX / (1000000ULL * table->multiplier)) goto invalid;
        if (*end != ',' && *end != '\0') goto invalid;
        for (unsigned i = 0; i < table->count; ++i) {
            if (table->nodes[i].can_id == (uint32_t)id) goto invalid;
        }
        DeadNode *node = &table->nodes[table->count++];
        node->can_id = (uint32_t)id;
        node->expected_ns = (uint64_t)period_ms * 1000000ULL;
        p = end;
        if (*p == ',') {
            ++p;
            if (!*p) goto invalid;
        }
    }
    return 0;
invalid:
    fprintf(stderr, "Invalid CANBENCH_DEAD_NODES: expected HEX_ID:period_ms[,HEX_ID:period_ms...]\n");
    return -1;
}

/* Must run periodically even if no frames arrive; producer only. */
static inline void dead_node_check(DeadNodeTable *table, uint64_t now_ns) {
    for (unsigned i = 0; i < table->count; ++i) {
        DeadNode *node = &table->nodes[i];
        if (!node->seen || node->silent || now_ns < node->last_seen_ns) continue;
        uint64_t limit_ns = node->expected_ns * table->multiplier;
        if (now_ns - node->last_seen_ns > limit_ns) {
            node->silent = 1;
            node->silence_events++;
        }
    }
}

/* Receive-side timestamp is monotonic; do not inspect queue/output state. */
static inline void dead_node_receive(DeadNodeTable *table, uint32_t raw_id,
                                     uint64_t now_ns) {
    if (raw_id & (CAN_EFF_FLAG | CAN_RTR_FLAG | CAN_ERR_FLAG)) return;
    uint32_t id = raw_id & CAN_SFF_MASK;
    for (unsigned i = 0; i < table->count; ++i) {
        DeadNode *node = &table->nodes[i];
        if (node->can_id != id) continue;
        /* Check immediately before updating last_seen, in case the arrival
           itself is the first event after a prolonged silence. */
        if (node->seen && now_ns >= node->last_seen_ns &&
            now_ns - node->last_seen_ns > node->expected_ns * table->multiplier &&
            !node->silent) {
            node->silent = 1;
            node->silence_events++;
        }
        if (node->silent) {
            node->silent = 0;
            node->recoveries++;
        }
        node->seen = 1;
        node->last_seen_ns = now_ns;
        node->frames++;
        return;
    }
}

static inline void dead_node_print(const DeadNodeTable *table) {
    if (!table->count) return;
    printf("Dead-node monitoring: %u IDs | threshold=%ux expected period\n",
           table->count, table->multiplier);
    for (unsigned i = 0; i < table->count; ++i) {
        const DeadNode *n = &table->nodes[i];
        printf("  ID 0x%03X: %s | frames=%" PRIu64
               " | silence events=%" PRIu64 " | recoveries=%" PRIu64 "\n",
               n->can_id, !n->seen ? "NOT_SEEN" : (n->silent ? "SILENT" : "ACTIVE"),
               n->frames, n->silence_events, n->recoveries);
    }
}

static inline int dead_node_export_csv(const DeadNodeTable *table, const char *path) {
    FILE *f = fopen(path, "w");
    if (!f) { perror("dead-node CSV fopen"); return -1; }
    int err = fprintf(f, "can_id,expected_period_ms,threshold_ms,frames,status,silence_events,recoveries\n") < 0;
    for (unsigned i = 0; i < table->count && !err; ++i) {
        const DeadNode *n = &table->nodes[i];
        err = fprintf(f, "0x%03X,%.3f,%.3f,%" PRIu64 ",%s,%" PRIu64 ",%" PRIu64 "\n",
                      n->can_id, n->expected_ns / 1000000.0,
                      n->expected_ns * table->multiplier / 1000000.0,
                      n->frames, !n->seen ? "NOT_SEEN" : (n->silent ? "SILENT" : "ACTIVE"),
                      n->silence_events, n->recoveries) < 0;
    }
    if (fclose(f) != 0) err = 1;
    if (err) fprintf(stderr, "Failed to write dead-node CSV: %s\n", path);
    return err ? -1 : 0;
}

#endif