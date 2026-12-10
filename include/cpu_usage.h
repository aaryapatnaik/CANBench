
#ifndef CANBENCH_CPU_USAGE_H
#define CANBENCH_CPU_USAGE_H

#include <stdint.h>
#include <stdio.h>
#include <sys/resource.h>
#include <sys/time.h>

typedef struct {
    struct rusage start;
} CpuUsage;

static inline double cpu_timeval_seconds(struct timeval tv) {
    return (double)tv.tv_sec + (double)tv.tv_usec / 1000000.0;
}

/* Capture resource counters before the worker threads start. */
static inline int cpu_usage_start(CpuUsage *usage) {
    if (getrusage(RUSAGE_SELF, &usage->start) != 0) {
        perror("getrusage(start)");
        return -1;
    }
    return 0;
}

/* Report CPU, context switches, and memory metrics after shutdown. */
static inline int cpu_usage_print(const CpuUsage *usage,
                                  uint64_t frames_written,
                                  double wall_seconds) {
    struct rusage end;

    if (getrusage(RUSAGE_SELF, &end) != 0) {
        perror("getrusage(end)");
        return -1;
    }

    double user_s = cpu_timeval_seconds(end.ru_utime)
                  - cpu_timeval_seconds(usage->start.ru_utime);

    double system_s = cpu_timeval_seconds(end.ru_stime)
                    - cpu_timeval_seconds(usage->start.ru_stime);

    double cpu_s = user_s + system_s;

    long voluntary = end.ru_nvcsw - usage->start.ru_nvcsw;
    long involuntary = end.ru_nivcsw - usage->start.ru_nivcsw;
    long total_switches = voluntary + involuntary;

    printf("CPU usage (process, all threads): user=%.6f s | system=%.6f s | total=%.6f s\n",
           user_s, system_s, cpu_s);

    if (frames_written > 0) {
        printf("CPU per written frame: %.3f us/frame | Average process CPU: %.2f%% of one core\n",
               cpu_s * 1e6 / (double)frames_written,
               wall_seconds > 0.0
                   ? 100.0 * cpu_s / wall_seconds : 0.0);
    } else {
        printf("CPU per written frame: n/a (no frames written)");
        if (wall_seconds > 0.0)
            printf(" | Average process CPU: %.2f%% of one core",
                   100.0 * cpu_s / wall_seconds);
        printf("\n");
    }

    printf("Context switches (process): voluntary=%ld | involuntary=%ld | total=%ld\n",
           voluntary, involuntary, total_switches);

    if (frames_written > 0) {
        printf("Context switches per 1000 written frames: voluntary=%.3f | involuntary=%.3f | total=%.3f\n",
               1000.0 * (double)voluntary / (double)frames_written,
               1000.0 * (double)involuntary / (double)frames_written,
               1000.0 * (double)total_switches / (double)frames_written);
    } else {
        printf("Context switches per 1000 written frames: n/a (no frames written)\n");
    }

    /* Step 6: Memory usage and page faults.
       Linux reports ru_maxrss in KiB.
       Peak RSS is a high-water mark, not an additive counter. */
    double peak_rss_mib = (double)end.ru_maxrss / 1024.0;

    /* Fault counts are cumulative, so subtract the baseline. */
    long minor_faults = end.ru_minflt - usage->start.ru_minflt;
    long major_faults = end.ru_majflt - usage->start.ru_majflt;

    printf("Memory usage: peak RSS=%.3f MiB (%ld KiB)\n",
           peak_rss_mib, end.ru_maxrss);

    printf("Page faults during capture: minor=%ld | major=%ld\n",
           minor_faults, major_faults);

    return 0;
}

#endif