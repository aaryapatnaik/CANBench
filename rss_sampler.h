#ifndef CANBENCH_RSS_SAMPLER_H
#define CANBENCH_RSS_SAMPLER_H

#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

/* One /proc read per second, in an independent thread. No hot-path work. */
typedef struct {
    pthread_t thread;
    pthread_mutex_t mutex;
    pthread_cond_t cond;
    FILE *csv;
    struct timespec start;
    int stop;
    int error;
    int running;
} RssSampler;

static inline int rss_read_kib(long *rss, long *hwm) {
    FILE *f = fopen("/proc/self/status", "r");
    if (!f) return -1;
    char line[256];
    *rss = -1;
    *hwm = -1;
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "VmRSS:", 6) == 0)
            (void)sscanf(line + 6, "%ld", rss);
        else if (strncmp(line, "VmHWM:", 6) == 0)
            (void)sscanf(line + 6, "%ld", hwm);
    }
    int bad = ferror(f);
    if (fclose(f) != 0) bad = 1;
    return bad || *rss < 0 || *hwm < 0 ? -1 : 0;
}

static inline double rss_elapsed_seconds(struct timespec now,
                                         struct timespec start) {
    return (double)(now.tv_sec - start.tv_sec) +
           (double)(now.tv_nsec - start.tv_nsec) / 1e9;
}

static inline void *rss_sampler_thread(void *arg) {
    RssSampler *s = arg;
    struct timespec next = s->start;
    for (;;) {
        struct timespec now;
        long rss, hwm;
        if (clock_gettime(CLOCK_MONOTONIC, &now) != 0 ||
            rss_read_kib(&rss, &hwm) != 0 ||
            fprintf(s->csv, "%.6f,%ld,%ld\n",
                    rss_elapsed_seconds(now, s->start), rss, hwm) < 0) {
            s->error = 1;
            break;
        }
        ++next.tv_sec;
        pthread_mutex_lock(&s->mutex);
        while (!s->stop) {
            int rc = pthread_cond_timedwait(&s->cond, &s->mutex, &next);
            if (rc == ETIMEDOUT) break;
            if (rc != 0) { s->error = 1; s->stop = 1; break; }
        }
        int stop = s->stop;
        pthread_mutex_unlock(&s->mutex);
        if (stop) break;
    }
    return NULL;
}

static inline int rss_sampler_start(RssSampler *s, const char *path) {
    memset(s, 0, sizeof(*s));
    s->csv = fopen(path, "w");
    if (!s->csv) { perror("RSS CSV fopen"); return -1; }
    if (fprintf(s->csv, "elapsed_s,vmrss_kib,vmhwm_kib\n") < 0) goto fail_file;
    if (pthread_mutex_init(&s->mutex, NULL) != 0) goto fail_file;
    pthread_condattr_t attr;
    if (pthread_condattr_init(&attr) != 0) goto fail_mutex;
    if (pthread_condattr_setclock(&attr, CLOCK_MONOTONIC) != 0) {
        pthread_condattr_destroy(&attr);
        goto fail_mutex;
    }
    int rc = pthread_cond_init(&s->cond, &attr);
    pthread_condattr_destroy(&attr);
    if (rc != 0) goto fail_mutex;
    if (clock_gettime(CLOCK_MONOTONIC, &s->start) != 0) goto fail_cond;
    rc = pthread_create(&s->thread, NULL, rss_sampler_thread, s);
    if (rc != 0) goto fail_cond;
    s->running = 1;
    return 0;
fail_cond:
    pthread_cond_destroy(&s->cond);
fail_mutex:
    pthread_mutex_destroy(&s->mutex);
fail_file:
    fclose(s->csv);
    s->csv = NULL;
    fprintf(stderr, "Failed to start RSS sampler\n");
    return -1;
}

static inline int rss_sampler_stop(RssSampler *s) {
    if (!s->running) return -1;
    pthread_mutex_lock(&s->mutex);
    s->stop = 1;
    pthread_cond_signal(&s->cond);
    pthread_mutex_unlock(&s->mutex);
    int err = pthread_join(s->thread, NULL) != 0 || s->error;
    if (fclose(s->csv) != 0) err = 1;
    pthread_cond_destroy(&s->cond);
    pthread_mutex_destroy(&s->mutex);
    s->running = 0;
    return err ? -1 : 0;
}

#endif