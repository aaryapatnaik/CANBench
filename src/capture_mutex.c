
#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <linux/can.h>
#include <linux/can/raw.h>
#include <net/if.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "latency_hist.h"
#include "throughput_interval.h"
#include "jitter_per_id.h"
#include "cpu_usage.h"
#include "rss_sampler.h"
#include "can_bus_stats.h"
#include "dead_node.h"
#include "run_summary.h"

#define CAPACITY 4096

typedef struct {
    uint64_t timestamp_ns;
    uint32_t can_id;
    uint32_t sequence;
    uint8_t dlc;
    uint8_t data[8];
} LogRecord;

typedef struct {
    LogRecord items[CAPACITY];
    size_t head, tail, count;
    int finished;
    pthread_mutex_t mutex;
    pthread_cond_t not_empty;
} Queue;

typedef struct {
    int socket_fd;
    FILE *output;
    Queue queue;

    uint64_t received, queued, dropped_full, written;

    LatencyHistogram latency;
    ThroughputIntervals throughput;
    JitterTable jitter;
    CanBusStats can_stats;
    DeadNodeTable dead_nodes;

    uint64_t kernel_drops;
    uint32_t previous_overflow;
    int have_overflow;
    int write_error;
    int receive_error;
} Context;

static volatile sig_atomic_t stop_requested = 0;

static void handle_signal(int sig) {
    (void)sig;
    stop_requested = 1;
}

static uint64_t monotonic_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);

    return (uint64_t)ts.tv_sec * 1000000000ULL +
           (uint64_t)ts.tv_nsec;
}

static void *producer(void *arg) {
    Context *ctx = arg;

    struct pollfd pfd = {
        .fd = ctx->socket_fd,
        .events = POLLIN
    };

    uint32_t sequence = 0;

    while (!stop_requested) {
        int ready = poll(
            &pfd,
            1,
            ctx->dead_nodes.count ? 10 : 200
        );

        if (ready < 0) {
            if (errno == EINTR) continue;

            perror("poll");
            ctx->receive_error = 1;
            break;
        }

        if (ready == 0) {
            dead_node_check(&ctx->dead_nodes, monotonic_ns());
            continue;
        }

        if (!(pfd.revents & POLLIN)) {
            fprintf(
                stderr,
                "CAN socket poll error (revents=0x%x)\n",
                pfd.revents
            );

            ctx->receive_error = 1;
            break;
        }

        struct can_frame frame;
        char control[CMSG_SPACE(sizeof(uint32_t))];

        struct iovec iov = {
            .iov_base = &frame,
            .iov_len = sizeof(frame)
        };

        struct msghdr msg = {
            .msg_iov = &iov,
            .msg_iovlen = 1,
            .msg_control = control,
            .msg_controllen = sizeof(control)
        };

        ssize_t n = recvmsg(ctx->socket_fd, &msg, 0);

        if (n < 0 && errno == EINTR) continue;

        if (n < 0) {
            perror("recvmsg");
            ctx->receive_error = 1;
            break;
        }

        if (
            n != (ssize_t)sizeof(frame) ||
            (msg.msg_flags & (MSG_TRUNC | MSG_CTRUNC))
        ) {
            fprintf(stderr, "Invalid or truncated CAN message\n");
            ctx->receive_error = 1;
            break;
        }

        for (
            struct cmsghdr *cmsg = CMSG_FIRSTHDR(&msg);
            cmsg != NULL;
            cmsg = CMSG_NXTHDR(&msg, cmsg)
        ) {
            if (
                cmsg->cmsg_level == SOL_SOCKET &&
                cmsg->cmsg_type == SO_RXQ_OVFL &&
                cmsg->cmsg_len >= CMSG_LEN(sizeof(uint32_t))
            ) {
                uint32_t current;

                memcpy(
                    &current,
                    CMSG_DATA(cmsg),
                    sizeof(current)
                );

                if (ctx->have_overflow) {
                    ctx->kernel_drops +=
                        (uint32_t)(
                            current - ctx->previous_overflow
                        );
                } else {
                    ctx->kernel_drops += current;
                }

                ctx->previous_overflow = current;
                ctx->have_overflow = 1;
            }
        }

        LogRecord record = {0};

        record.timestamp_ns = monotonic_ns();
        record.can_id = frame.can_id;
        record.sequence = sequence++;
        record.dlc = frame.can_dlc;

        memcpy(
            record.data,
            frame.data,
            sizeof(record.data)
        );

        dead_node_check(
            &ctx->dead_nodes,
            record.timestamp_ns
        );

        dead_node_receive(
            &ctx->dead_nodes,
            record.can_id,
            record.timestamp_ns
        );

        jitter_record(
            &ctx->jitter,
            record.can_id,
            record.timestamp_ns
        );

        can_stats_record(
            &ctx->can_stats,
            record.can_id,
            record.dlc
        );

        ctx->received++;

        pthread_mutex_lock(&ctx->queue.mutex);

        if (ctx->queue.count == CAPACITY) {
            ctx->dropped_full++;
        } else {
            ctx->queue.items[ctx->queue.tail] = record;

            ctx->queue.tail =
                (ctx->queue.tail + 1) % CAPACITY;

            ctx->queue.count++;
            ctx->queued++;

            pthread_cond_signal(&ctx->queue.not_empty);
        }

        pthread_mutex_unlock(&ctx->queue.mutex);
    }

    pthread_mutex_lock(&ctx->queue.mutex);

    ctx->queue.finished = 1;
    pthread_cond_signal(&ctx->queue.not_empty);

    pthread_mutex_unlock(&ctx->queue.mutex);

    return NULL;
}

static void *consumer(void *arg) {
    Context *ctx = arg;

    for (;;) {
        LogRecord record;

        pthread_mutex_lock(&ctx->queue.mutex);

        /* Recheck after every wakeup. Once production ends, drain
         * any remaining records before exiting on an empty queue. */
        while (
            ctx->queue.count == 0 &&
            !ctx->queue.finished
        ) {
            pthread_cond_wait(
                &ctx->queue.not_empty,
                &ctx->queue.mutex
            );
        }

        if (
            ctx->queue.count == 0 &&
            ctx->queue.finished
        ) {
            pthread_mutex_unlock(&ctx->queue.mutex);
            break;
        }

        record = ctx->queue.items[ctx->queue.head];

        ctx->queue.head =
            (ctx->queue.head + 1) % CAPACITY;

        ctx->queue.count--;

        pthread_mutex_unlock(&ctx->queue.mutex);

        if (
            fwrite(
                &record,
                sizeof(record),
                1,
                ctx->output
            ) != 1
        ) {
            perror("fwrite");
            ctx->write_error = 1;
            stop_requested = 1;
            break;
        }

        uint64_t write_ns = monotonic_ns();

        latency_record(
            &ctx->latency,
            record.timestamp_ns,
            write_ns
        );

        throughput_record(
            &ctx->throughput,
            write_ns
        );

        ctx->written++;
    }

    return NULL;
}

static void usage(FILE *out) {
    fputs("Usage: capture_mutex [-i IFACE] [-o FILE]\n"
          "   or: capture_mutex IFACE FILE [latency.csv [throughput.csv\n"
          "       [jitter.csv [memory.csv [can_stats.csv [dead_nodes.csv]]]]]]\n"
          "  -i, --interface IFACE  CAN interface (default: vcan0)\n"
          "  -o, --output FILE      Overwrite binary log (default: can_mutex.bin)\n"
          "  -h, --help             Show this help and exit\n"
          "Use positional arguments for optional CSV files.\n"
          "Set CANBENCH_SUMMARY_JSON to export a JSON summary.\n"
          "Press Ctrl+C to stop and drain the queue.\n", out);
}

static int run_capture(int argc, char **argv);

int main(int argc, char **argv) {
    char *args[] = {argv[0], "vcan0", "can_mutex.bin", NULL};

    if (argc == 1 || argv[1][0] == '-') {
        for (int i = 1; i < argc; i++) {
            const char *opt = argv[i];

            if (!strcmp(opt, "-h") || !strcmp(opt, "--help")) {
                usage(stdout);
                return 0;
            }

            int slot;

            if (!strcmp(opt, "-i") || !strcmp(opt, "--interface")) {
                slot = 1;
            } else if (!strcmp(opt, "-o") || !strcmp(opt, "--output")) {
                slot = 2;
            } else {
                fprintf(stderr, "capture_mutex: unexpected argument '%s'\n", opt);
                usage(stderr);
                return 2;
            }

            if (++i >= argc || !argv[i][0] || argv[i][0] == '-') {
                fprintf(stderr, "capture_mutex: %s requires a value\n", opt);
                return 2;
            }

            args[slot] = argv[i];
        }

        argc = 3;
        argv = args;
    }

    if (argc < 3 || argc > 9) {
        usage(stderr);
        return 2;
    }

    if (!argv[1][0] || strlen(argv[1]) >= IFNAMSIZ) {
        fprintf(stderr, "capture_mutex: interface must be 1 to %d bytes\n",
                IFNAMSIZ - 1);
        return 2;
    }

    const char *summary = getenv("CANBENCH_SUMMARY_JSON");

    for (int i = 2; i < argc; i++) {
        if (!argv[i][0] || argv[i][0] == '-') {
            fprintf(stderr, "capture_mutex: expected a path at argument %d\n", i);
            return 2;
        }

        if (summary && !strcmp(summary, argv[i])) {
            fprintf(stderr, "capture_mutex: summary needs a separate file\n");
            return 2;
        }

        for (int j = 2; j < i; j++) {
            if (!strcmp(argv[i], argv[j])) {
                fprintf(stderr, "capture_mutex: duplicate output '%s'\n", argv[i]);
                return 2;
            }
        }
    }

    return run_capture(argc, argv);
}

static int run_capture(int argc, char **argv) {
    struct sigaction sa = {
        .sa_handler = handle_signal
    };

    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    Context *ctx = calloc(1, sizeof(*ctx));

    if (!ctx) {
        perror("calloc");
        return 1;
    }

    if (dead_node_init(&ctx->dead_nodes) != 0) {
        free(ctx);
        return 1;
    }

    ctx->can_stats.bitrate =
        can_stats_parse_bitrate();

    if (!ctx->can_stats.bitrate) {
        free(ctx);
        return 1;
    }

    ctx->socket_fd = socket(PF_CAN, SOCK_RAW, CAN_RAW);

    if (ctx->socket_fd < 0) {
        perror("socket");
        free(ctx);
        return 1;
    }

    int enable = 1;

    if (
        setsockopt(
            ctx->socket_fd,
            SOL_SOCKET,
            SO_RXQ_OVFL,
            &enable,
            sizeof(enable)
        ) < 0
    ) {
        perror("setsockopt(SO_RXQ_OVFL)");
        close(ctx->socket_fd);
        free(ctx);
        return 1;
    }

    struct ifreq ifr = {0};

    if (strlen(argv[1]) >= sizeof(ifr.ifr_name)) {
        fprintf(stderr, "Interface name too long\n");
        close(ctx->socket_fd);
        free(ctx);
        return 1;
    }

    strcpy(ifr.ifr_name, argv[1]);

    if (
        ioctl(
            ctx->socket_fd,
            SIOCGIFINDEX,
            &ifr
        ) < 0
    ) {
        perror("SIOCGIFINDEX");
        close(ctx->socket_fd);
        free(ctx);
        return 1;
    }

    struct sockaddr_can addr = {
        .can_family = AF_CAN,
        .can_ifindex = ifr.ifr_ifindex
    };

    if (
        bind(
            ctx->socket_fd,
            (struct sockaddr *)&addr,
            sizeof(addr)
        ) < 0
    ) {
        perror("bind");
        close(ctx->socket_fd);
        free(ctx);
        return 1;
    }

    ctx->output = fopen(argv[2], "wb");

    if (!ctx->output) {
        perror("fopen");
        close(ctx->socket_fd);
        free(ctx);
        return 1;
    }

    pthread_mutex_init(&ctx->queue.mutex, NULL);
    pthread_cond_init(&ctx->queue.not_empty, NULL);

    CpuUsage cpu_usage;

    if (cpu_usage_start(&cpu_usage) != 0) {
        fclose(ctx->output);
        close(ctx->socket_fd);
        free(ctx);
        return 1;
    }

    uint64_t benchmark_start_ns = monotonic_ns();

    ctx->throughput.start_ns = benchmark_start_ns;

    pthread_t prod, cons;

    if (
        pthread_create(
            &cons,
            NULL,
            consumer,
            ctx
        ) != 0
    ) {
        fprintf(stderr, "Failed to create consumer\n");

        pthread_cond_destroy(&ctx->queue.not_empty);
        pthread_mutex_destroy(&ctx->queue.mutex);

        fclose(ctx->output);
        close(ctx->socket_fd);
        free(ctx);

        return 1;
    }

    if (
        pthread_create(
            &prod,
            NULL,
            producer,
            ctx
        ) != 0
    ) {
        fprintf(stderr, "Failed to create producer\n");

        pthread_mutex_lock(&ctx->queue.mutex);
        ctx->queue.finished = 1;
        pthread_cond_signal(&ctx->queue.not_empty);
        pthread_mutex_unlock(&ctx->queue.mutex);

        pthread_join(cons, NULL);

        pthread_cond_destroy(&ctx->queue.not_empty);
        pthread_mutex_destroy(&ctx->queue.mutex);

        fclose(ctx->output);
        close(ctx->socket_fd);
        free(ctx);

        return 1;
    }

    RssSampler sampler;

    int rss_started = 0;
    int rss_error = 0;

    if (argc >= 7) {
        rss_started =
            rss_sampler_start(&sampler, argv[6]) == 0;

        if (!rss_started)
            rss_error = 1;
    }

    printf(
        "Capturing on %s; press Ctrl+C to stop\n",
        argv[1]
    );

    fflush(stdout);

    pthread_join(prod, NULL);
    pthread_join(cons, NULL);

    int flush_error = fclose(ctx->output);

    if (rss_started) {
        if (rss_sampler_stop(&sampler) != 0) {
            rss_error = 1;
        } else {
            printf("Memory RSS CSV: %s\n", argv[6]);
        }
    }

    uint64_t benchmark_end_ns = monotonic_ns();

    double elapsed_s =
        (double)(
            benchmark_end_ns - benchmark_start_ns
        ) / 1e9;

    double frames_per_s =
        elapsed_s > 0.0
            ? (double)ctx->written / elapsed_s
            : 0.0;

    double mib_per_s =
        frames_per_s * sizeof(LogRecord) /
        (1024.0 * 1024.0);

    printf(
        "Received: %llu | Queued: %llu | "
        "Kernel socket drops (observed): %llu | "
        "Queue-full drops: %llu | Written: %llu\n",
        (unsigned long long)ctx->received,
        (unsigned long long)ctx->queued,
        (unsigned long long)ctx->kernel_drops,
        (unsigned long long)ctx->dropped_full,
        (unsigned long long)ctx->written
    );

    printf(
        "Elapsed (including drain): %.3f s | "
        "Written throughput: %.0f frames/s | "
        "Log rate: %.2f MiB/s\n",
        elapsed_s,
        frames_per_s,
        mib_per_s
    );

    int cpu_error =
        cpu_usage_print(
            &cpu_usage,
            ctx->written,
            elapsed_s
        ) != 0;

    latency_print_summary(&ctx->latency);
    jitter_print_summary(&ctx->jitter);
    can_stats_print(&ctx->can_stats, elapsed_s);
    dead_node_print(&ctx->dead_nodes);

    int csv_error = 0;

    if (argc >= 4) {
        csv_error =
            latency_export_csv(
                &ctx->latency,
                argv[3]
            ) != 0;

        if (!csv_error)
            printf("Latency histogram CSV: %s\n", argv[3]);
    }

    if (argc >= 5) {
        int throughput_error =
            throughput_export_csv(
                &ctx->throughput,
                benchmark_end_ns,
                argv[4]
            ) != 0;

        if (!throughput_error)
            printf("Throughput interval CSV: %s\n", argv[4]);

        csv_error |= throughput_error;
    }

    if (argc >= 6) {
        int jitter_error =
            jitter_export_csv(
                &ctx->jitter,
                argv[5]
            ) != 0;

        if (!jitter_error)
            printf("Per-ID jitter CSV: %s\n", argv[5]);

        csv_error |= jitter_error;
    }

    if (argc >= 8) {
        int can_error =
            can_stats_export_csv(
                &ctx->can_stats,
                elapsed_s,
                argv[7]
            ) != 0;

        if (!can_error)
            printf("Per-ID CAN stats CSV: %s\n", argv[7]);

        csv_error |= can_error;
    }

    if (argc >= 9) {
        int dead_error =
            dead_node_export_csv(
                &ctx->dead_nodes,
                argv[8]
            ) != 0;

        if (!dead_error)
            printf("Dead-node CSV: %s\n", argv[8]);

        csv_error |= dead_error;
    }

    /* Export the optional JSON summary after capture stops. */
    int summary_error = 0;

    const char *summary_path =
        getenv("CANBENCH_SUMMARY_JSON");

    if (summary_path && *summary_path) {
        RunSummary summary = {
            .implementation = "mutex",
            .interface_name = argv[1],

            .received = ctx->received,
            .queued = ctx->queued,
            .written = ctx->written,
            .kernel_drops = ctx->kernel_drops,
            .queue_drops = ctx->dropped_full,

            .elapsed_s = elapsed_s,

            .latency = &ctx->latency,
            .bus = &ctx->can_stats,
            .dead_nodes = &ctx->dead_nodes,
            .cpu_baseline = &cpu_usage,

            .capture_failed =
                ctx->write_error ||
                ctx->receive_error ||
                flush_error != 0 ||
                csv_error ||
                cpu_error ||
                rss_error
        };

        summary_error =
            run_summary_export_json(
                summary_path,
                &summary
            ) != 0;

        if (!summary_error)
            printf("Run summary JSON: %s\n", summary_path);
    }

    if (
        ctx->received !=
            ctx->queued + ctx->dropped_full ||
        ctx->queued != ctx->written
    ) {
        fprintf(
            stderr,
            "WARNING: incomplete queue-to-file delivery\n"
        );
    }

    pthread_cond_destroy(&ctx->queue.not_empty);
    pthread_mutex_destroy(&ctx->queue.mutex);

    close(ctx->socket_fd);

    int failed =
        ctx->write_error ||
        ctx->receive_error ||
        flush_error != 0 ||
        csv_error ||
        cpu_error ||
        rss_error ||
        summary_error;

    free(ctx);

    return failed ? 1 : 0;
}