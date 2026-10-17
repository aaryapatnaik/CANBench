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
    int write_error;
} Context;

static volatile sig_atomic_t stop_requested = 0;
static void handle_signal(int sig) { (void)sig; stop_requested = 1; }

static uint64_t monotonic_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static void *producer(void *arg) {
    Context *ctx = arg;
    struct pollfd pfd = {.fd = ctx->socket_fd, .events = POLLIN};
    uint32_t sequence = 0;
    while (!stop_requested) {
        int ready = poll(&pfd, 1, 200);
        if (ready < 0) {
            if (errno == EINTR) continue;
            perror("poll");
            break;
        }
        if (ready == 0) continue;
        if (!(pfd.revents & POLLIN)) {
            fprintf(stderr, "CAN socket poll error\n");
            break;
        }
        struct can_frame frame;
        ssize_t n = read(ctx->socket_fd, &frame, sizeof(frame));
        if (n < 0 && errno == EINTR) continue;
        if (n != (ssize_t)sizeof(frame)) {
            perror("CAN read");
            break;
        }
        LogRecord record = {0};
        record.timestamp_ns = monotonic_ns();
        record.can_id = frame.can_id;
        record.sequence = sequence++;
        record.dlc = frame.can_dlc;
        memcpy(record.data, frame.data, sizeof(record.data));
        ctx->received++;

        pthread_mutex_lock(&ctx->queue.mutex);
        if (ctx->queue.count == CAPACITY) {
            ctx->dropped_full++;
        } else {
            ctx->queue.items[ctx->queue.tail] = record;
            ctx->queue.tail = (ctx->queue.tail + 1) % CAPACITY;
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
        while (ctx->queue.count == 0 && !ctx->queue.finished)
            pthread_cond_wait(&ctx->queue.not_empty, &ctx->queue.mutex);
        if (ctx->queue.count == 0 && ctx->queue.finished) {
            pthread_mutex_unlock(&ctx->queue.mutex);
            break;
        }
        record = ctx->queue.items[ctx->queue.head];
        ctx->queue.head = (ctx->queue.head + 1) % CAPACITY;
        ctx->queue.count--;
        pthread_mutex_unlock(&ctx->queue.mutex);

        if (fwrite(&record, sizeof(record), 1, ctx->output) != 1) {
            perror("fwrite");
            ctx->write_error = 1;
            stop_requested = 1;
            break;
        }
        ctx->written++;
    }
    return NULL;
}

int main(int argc, char **argv) {
    if (argc != 3) {
        fprintf(stderr, "Usage: %s <interface> <output.bin>\n", argv[0]);
        return 1;
    }
    struct sigaction sa = {.sa_handler = handle_signal};
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    Context *ctx = calloc(1, sizeof(*ctx));
    if (!ctx) { perror("calloc"); return 1; }
    ctx->socket_fd = socket(PF_CAN, SOCK_RAW, CAN_RAW);
    if (ctx->socket_fd < 0) { perror("socket"); free(ctx); return 1; }
    struct ifreq ifr = {0};
    if (strlen(argv[1]) >= sizeof(ifr.ifr_name)) {
        fprintf(stderr, "Interface name too long\n");
        close(ctx->socket_fd); free(ctx); return 1;
    }
    strcpy(ifr.ifr_name, argv[1]);
    if (ioctl(ctx->socket_fd, SIOCGIFINDEX, &ifr) < 0) {
        perror("SIOCGIFINDEX"); close(ctx->socket_fd); free(ctx); return 1;
    }
    struct sockaddr_can addr = {.can_family = AF_CAN, .can_ifindex = ifr.ifr_ifindex};
    if (bind(ctx->socket_fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("bind"); close(ctx->socket_fd); free(ctx); return 1;
    }
    ctx->output = fopen(argv[2], "wb");
    if (!ctx->output) { perror("fopen"); close(ctx->socket_fd); free(ctx); return 1; }
    pthread_mutex_init(&ctx->queue.mutex, NULL);
    pthread_cond_init(&ctx->queue.not_empty, NULL);
    pthread_t prod, cons;
    if (pthread_create(&cons, NULL, consumer, ctx) != 0) {
        fprintf(stderr, "Failed to create consumer\n");
        fclose(ctx->output); close(ctx->socket_fd); free(ctx); return 1;
    }
    if (pthread_create(&prod, NULL, producer, ctx) != 0) {
        fprintf(stderr, "Failed to create producer\n");
        pthread_mutex_lock(&ctx->queue.mutex);
        ctx->queue.finished = 1;
        pthread_cond_signal(&ctx->queue.not_empty);
        pthread_mutex_unlock(&ctx->queue.mutex);
        pthread_join(cons, NULL);
        fclose(ctx->output); close(ctx->socket_fd); free(ctx); return 1;
    }
    printf("Capturing on %s; press Ctrl+C to stop\n", argv[1]);
    pthread_join(prod, NULL);
    pthread_join(cons, NULL);
    int flush_error = fclose(ctx->output);
    printf("Received: %llu | Queued: %llu | Queue-full drops: %llu | Written: %llu\n",
           (unsigned long long)ctx->received, (unsigned long long)ctx->queued,
           (unsigned long long)ctx->dropped_full, (unsigned long long)ctx->written);
    pthread_cond_destroy(&ctx->queue.not_empty);
    pthread_mutex_destroy(&ctx->queue.mutex);
    close(ctx->socket_fd);
    int failed = ctx->write_error || flush_error != 0;
    free(ctx);
    return failed ? 1 : 0;
}
