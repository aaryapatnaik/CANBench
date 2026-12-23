
#ifndef CANBENCH_RUN_SUMMARY_H
#define CANBENCH_RUN_SUMMARY_H

/* Export the JSON summary after capture to keep formatting out of the frame loop. */
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/resource.h>
#include "latency_hist.h"
#include "cpu_usage.h"
#include "can_bus_stats.h"
#include "dead_node.h"

typedef struct {
    const char *implementation;
    const char *interface_name;
    uint64_t received, queued, written, kernel_drops, queue_drops;
    double elapsed_s;
    const LatencyHistogram *latency;
    const CanBusStats *bus;
    const DeadNodeTable *dead_nodes;
    const CpuUsage *cpu_baseline;
    int capture_failed;
} RunSummary;

/* Escape special characters in JSON strings. */
static inline void summary_json_string(FILE *f, const char *s) {
    fputc('"', f);
    for (const unsigned char *p = (const unsigned char *)s; *p; ++p) {
        switch (*p) {
            case '"': fputs("\\\"", f); break;
            case '\\': fputs("\\\\", f); break;
            case '\n': fputs("\\n", f); break;
            case '\r': fputs("\\r", f); break;
            case '\t': fputs("\\t", f); break;
            default:
                if (*p < 0x20)
                    fprintf(f, "\\u%04x", (unsigned)*p);
                else
                    fputc(*p, f);
        }
    }
    fputc('"', f);
}

/* Histogram percentile is a bucket upper bound. */
static inline int summary_percentile_us(
    const LatencyHistogram *hist,
    unsigned pct,
    uint32_t *value_us
) {
    if (!hist->samples) return 0;

    uint64_t rank = (hist->samples / 100u) * pct +
                    ((hist->samples % 100u) * pct + 99u) / 100u;

    uint64_t count = 0;

    for (uint32_t i = 0; i <= LATENCY_BUCKETS; ++i) {
        count += hist->buckets[i];

        if (count >= rank) {
            if (i == LATENCY_BUCKETS)
                return -1;

            *value_us = i + 1u;
            return 1;
        }
    }

    return 0;
}

static inline void summary_write_percentile(
    FILE *f,
    const LatencyHistogram *h,
    unsigned pct
) {
    uint32_t upper = 0;
    int state = summary_percentile_us(h, pct, &upper);

    if (state > 0)
        fprintf(f, "%u", upper);
    else
        fputs("null", f);
}

static inline int run_summary_export_json(
    const char *path,
    const RunSummary *s
) {
    struct rusage end;

    if (getrusage(RUSAGE_SELF, &end) != 0) {
        perror("getrusage(JSON)");
        return -1;
    }

    FILE *f = fopen(path, "w");
    if (!f) {
        perror("summary JSON fopen");
        return -1;
    }

    double user_s =
        cpu_timeval_seconds(end.ru_utime) -
        cpu_timeval_seconds(s->cpu_baseline->start.ru_utime);

    double system_s =
        cpu_timeval_seconds(end.ru_stime) -
        cpu_timeval_seconds(s->cpu_baseline->start.ru_stime);

    double total_s = user_s + system_s;

    long voluntary =
        end.ru_nvcsw - s->cpu_baseline->start.ru_nvcsw;

    long involuntary =
        end.ru_nivcsw - s->cpu_baseline->start.ru_nivcsw;

    long minor =
        end.ru_minflt - s->cpu_baseline->start.ru_minflt;

    long major =
        end.ru_majflt - s->cpu_baseline->start.ru_majflt;

    double fps = s->elapsed_s > 0
        ? s->written / s->elapsed_s
        : 0;

    double load_pct =
        (s->elapsed_s > 0 && s->bus->bitrate)
        ? 100.0 * (double)s->bus->total_bits /
          (s->elapsed_s * s->bus->bitrate)
        : 0;

    fputs(
        "{\n"
        "  \"schema_version\": 1,\n"
        "  \"implementation\": ",
        f
    );

    summary_json_string(f, s->implementation);

    fputs(",\n  \"interface\": ", f);
    summary_json_string(f, s->interface_name);

    fprintf(
        f,
        ",\n  \"capture_failed\": %s,\n"
        "  \"elapsed_s\": %.9f,\n"
        "  \"frames\": {"
        "\"received\": %" PRIu64 ", "
        "\"queued\": %" PRIu64 ", "
        "\"written\": %" PRIu64 ", "
        "\"kernel_drops_observed\": %" PRIu64 ", "
        "\"queue_full_drops\": %" PRIu64 "},\n"
        "  \"throughput\": {"
        "\"written_frames_per_s\": %.6f, "
        "\"log_mib_per_s\": %.6f},\n"
        "  \"latency\": {"
        "\"samples\": %" PRIu64 ", "
        "\"p50_upper_us\": ",
        s->capture_failed ? "true" : "false",
        s->elapsed_s,
        s->received,
        s->queued,
        s->written,
        s->kernel_drops,
        s->queue_drops,
        fps,
        fps * 24.0 / (1024.0 * 1024.0),
        s->latency->samples
    );

    summary_write_percentile(f, s->latency, 50);

    fputs(", \"p95_upper_us\": ", f);
    summary_write_percentile(f, s->latency, 95);

    fputs(", \"p99_upper_us\": ", f);
    summary_write_percentile(f, s->latency, 99);

    if (s->latency->samples) {
        fprintf(
            f,
            ", \"max_us\": %.3f",
            s->latency->max_ns / 1000.0
        );
    } else {
        fputs(", \"max_us\": null", f);
    }

    fprintf(
        f,
        ", \"percentile_overflow_threshold_us\": %u},\n",
        LATENCY_BUCKETS
    );

    fprintf(
        f,
        "  \"cpu\": {"
        "\"user_s\": %.6f, "
        "\"system_s\": %.6f, "
        "\"total_s\": %.6f, "
        "\"us_per_written_frame\": ",
        user_s,
        system_s,
        total_s
    );

    if (s->written)
        fprintf(f, "%.6f", total_s * 1e6 / s->written);
    else
        fputs("null", f);

    fprintf(
        f,
        ", \"average_one_core_pct\": %.6f},\n",
        s->elapsed_s > 0
            ? 100.0 * total_s / s->elapsed_s
            : 0
    );

    fprintf(
        f,
        "  \"context_switches\": {"
        "\"voluntary\": %ld, "
        "\"involuntary\": %ld, "
        "\"total\": %ld},\n",
        voluntary,
        involuntary,
        voluntary + involuntary
    );

    fprintf(
        f,
        "  \"memory\": {"
        "\"peak_rss_kib\": %ld, "
        "\"minor_faults\": %ld, "
        "\"major_faults\": %ld},\n",
        end.ru_maxrss,
        minor,
        major
    );

    fprintf(
        f,
        "  \"bus\": {"
        "\"bitrate_bps\": %u, "
        "\"estimated_bits\": %" PRIu64 ", "
        "\"estimated_load_pct\": %.6f, "
        "\"error_frames\": %" PRIu64 ", "
        "\"untracked_frames\": %" PRIu64 ", "
        "\"wire_load_measured\": false},\n",
        s->bus->bitrate,
        s->bus->total_bits,
        load_pct,
        s->bus->error_frames,
        s->bus->untracked_frames
    );

    fprintf(
        f,
        "  \"dead_nodes\": {"
        "\"threshold_multiplier\": %u, "
        "\"nodes\": [",
        s->dead_nodes->multiplier
    );

    for (unsigned i = 0; i < s->dead_nodes->count; ++i) {
        const DeadNode *n = &s->dead_nodes->nodes[i];

        if (i) fputc(',', f);

        fprintf(
            f,
            "\n    {"
            "\"can_id\": \"0x%03X\", "
            "\"expected_period_ms\": %.3f, "
            "\"status\": \"%s\", "
            "\"frames\": %" PRIu64 ", "
            "\"silence_events\": %" PRIu64 ", "
            "\"recoveries\": %" PRIu64 "}",
            n->can_id,
            n->expected_ns / 1e6,
            !n->seen
                ? "NOT_SEEN"
                : (n->silent ? "SILENT" : "ACTIVE"),
            n->frames,
            n->silence_events,
            n->recoveries
        );
    }

    fputs("\n  ]}\n}\n", f);

    int bad = ferror(f);
    if (fclose(f) != 0) bad = 1;

    if (bad)
        fprintf(stderr, "Failed to write summary JSON: %s\n", path);

    return bad ? -1 : 0;
}

#endif