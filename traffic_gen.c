
#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <errno.h>

#include <sys/socket.h>
#include <net/if.h>
#include <linux/can.h>
#include <linux/can/raw.h>

#define MAX_NODES 32
#define FRAMES_PER_NODE 10
#define NS_PER_SEC 1000000000ULL

typedef enum {
    PATTERN_FIXED,
    PATTERN_COUNTER,
    PATTERN_ALTERNATE,
    PATTERN_RANDOM
} PayloadPattern;

typedef struct {
    uint32_t can_id;
    uint32_t rate;
    uint8_t dlc;
    PayloadPattern pattern;

    uint32_t rng_state;
    uint64_t interval_ns;
    uint64_t next_send_ns;
    uint32_t sent;
} NodeConfig;

// Return monotonic time in nanoseconds
uint64_t get_time_ns(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);

    return (uint64_t)ts.tv_sec * NS_PER_SEC + ts.tv_nsec;
}

// Deterministic PRNG
uint32_t prng_next(uint32_t *state)
{
    uint32_t x = *state;

    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;

    *state = x;
    return x;
}

// Generate independent PRNG state for each CAN ID
uint32_t make_node_seed(uint32_t seed, uint32_t id)
{
    uint32_t x = seed ^ (id * 0x9E3779B9u);

    x ^= x >> 16;
    x *= 0x7FEB352Du;
    x ^= x >> 15;
    x *= 0x846CA68Bu;
    x ^= x >> 16;

    if (x == 0) {
        x = 1;
    }

    return x;
}

// Parse ID:RATE:DLC:PATTERN
int parse_node(const char *arg, NodeConfig *node)
{
    unsigned int id, rate, dlc;
    char pattern[32];
    char extra;

    if (sscanf(arg, "%x:%u:%u:%31[a-z]%c",
               &id, &rate, &dlc, pattern, &extra) != 4) {
        return -1;
    }

    if (id > 0x7FF || rate == 0 ||
        rate > 1000000 || dlc > 8) {
        return -1;
    }

    node->can_id = id;
    node->rate = rate;
    node->dlc = (uint8_t)dlc;
    node->interval_ns = NS_PER_SEC / rate;
    node->next_send_ns = 0;
    node->sent = 0;

    if (strcmp(pattern, "fixed") == 0) {
        node->pattern = PATTERN_FIXED;
    } else if (strcmp(pattern, "counter") == 0) {
        node->pattern = PATTERN_COUNTER;
    } else if (strcmp(pattern, "alternate") == 0) {
        node->pattern = PATTERN_ALTERNATE;
    } else if (strcmp(pattern, "random") == 0) {
        node->pattern = PATTERN_RANDOM;
    } else {
        return -1;
    }

    return 0;
}

// Construct CAN frame
void build_frame(NodeConfig *node, struct can_frame *frame)
{
    memset(frame, 0, sizeof(*frame));

    frame->can_id = node->can_id;
    frame->can_dlc = node->dlc;

    for (int i = 0; i < node->dlc; i++) {
        switch (node->pattern) {
            case PATTERN_FIXED:
                frame->data[i] = 0xAA;
                break;

            case PATTERN_COUNTER:
                frame->data[i] = (uint8_t)node->sent;
                break;

            case PATTERN_ALTERNATE:
                frame->data[i] = (node->sent % 2 == 0)
                    ? 0xAA : 0x55;
                break;

            case PATTERN_RANDOM:
                frame->data[i] =
                    (uint8_t)(prng_next(&node->rng_state) & 0xFF);
                break;
        }
    }
}

// Sleep until an absolute monotonic deadline
int sleep_until_ns(uint64_t deadline_ns)
{
    struct timespec deadline = {
        .tv_sec = (time_t)(deadline_ns / NS_PER_SEC),
        .tv_nsec = (long)(deadline_ns % NS_PER_SEC)
    };

    int result;

    do {
        result = clock_nanosleep(
            CLOCK_MONOTONIC,
            TIMER_ABSTIME,
            &deadline,
            NULL
        );
    } while (result == EINTR);

    if (result != 0) {
        errno = result;
        perror("clock_nanosleep");
        return -1;
    }

    return 0;
}

int main(int argc, char *argv[])
{
    NodeConfig nodes[MAX_NODES] = {0};
    int num_nodes = 0;

    uint32_t seed = 1;
    int unthrottled = 0;

    // Parse command-line arguments
    for (int i = 1; i < argc; i++) {

        if (strcmp(argv[i], "--seed") == 0) {
            if (++i >= argc) {
                fprintf(stderr, "Missing seed value\n");
                return 1;
            }

            char *end;
            errno = 0;

            unsigned long value = strtoul(argv[i], &end, 10);

            if (errno != 0 || *argv[i] == '\0' ||
                *end != '\0' || value > UINT32_MAX ||
                argv[i][0] == '-') {
                fprintf(stderr, "Invalid seed\n");
                return 1;
            }

            seed = (uint32_t)value;

        } else if (strcmp(argv[i], "--unthrottled") == 0) {
            unthrottled = 1;

        } else {
            if (num_nodes >= MAX_NODES) {
                fprintf(stderr, "Too many CAN nodes\n");
                return 1;
            }

            if (parse_node(argv[i], &nodes[num_nodes]) < 0) {
                fprintf(stderr, "Invalid node: %s\n", argv[i]);
                return 1;
            }

            // Reject duplicate CAN IDs
            for (int j = 0; j < num_nodes; j++) {
                if (nodes[j].can_id == nodes[num_nodes].can_id) {
                    fprintf(stderr, "Duplicate CAN ID\n");
                    return 1;
                }
            }

            num_nodes++;
        }
    }

    if (num_nodes == 0) {
        fprintf(stderr,
            "Usage: %s [--seed N] [--unthrottled] "
            "ID:RATE:DLC:PATTERN [...]\n"
            "Patterns: fixed, counter, alternate, random\n",
            argv[0]);
        return 1;
    }

    // Initialize PRNG state for each node
    for (int i = 0; i < num_nodes; i++) {
        nodes[i].rng_state =
            make_node_seed(seed, nodes[i].can_id);
    }

    // Create CAN socket
    int sock = socket(PF_CAN, SOCK_RAW, CAN_RAW);

    if (sock < 0) {
        perror("socket");
        return 1;
    }

    unsigned int ifindex = if_nametoindex("vcan0");

    if (ifindex == 0) {
        perror("if_nametoindex");
        close(sock);
        return 1;
    }

    struct sockaddr_can addr = {0};
    addr.can_family = AF_CAN;
    addr.can_ifindex = ifindex;

    if (bind(sock, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("bind");
        close(sock);
        return 1;
    }

    uint64_t start_ns = get_time_ns();

    for (int i = 0; i < num_nodes; i++) {
        nodes[i].next_send_ns = start_ns;
    }

    printf("Starting %d CAN nodes (seed=%u, mode=%s)\n",
           num_nodes,
           seed,
           unthrottled ? "unthrottled" : "paced");

    int completed = 0;
    int round_robin = 0;

    while (completed < num_nodes) {
        int selected = -1;

        if (unthrottled) {
            // Rotate between nodes fairly
            for (int j = 0; j < num_nodes; j++) {
                int i = (round_robin + j) % num_nodes;

                if (nodes[i].sent < FRAMES_PER_NODE) {
                    selected = i;
                    round_robin = (i + 1) % num_nodes;
                    break;
                }
            }

        } else {
            // Select node with earliest absolute deadline
            for (int i = 0; i < num_nodes; i++) {
                if (nodes[i].sent >= FRAMES_PER_NODE) {
                    continue;
                }

                if (selected == -1 ||
                    nodes[i].next_send_ns <
                    nodes[selected].next_send_ns) {
                    selected = i;
                }
            }
        }

        if (selected == -1) {
            break;
        }

        NodeConfig *node = &nodes[selected];

        // Absolute-deadline pacing
        if (!unthrottled) {
            if (sleep_until_ns(node->next_send_ns) < 0) {
                close(sock);
                return 1;
            }
        }

        struct can_frame frame;
        build_frame(node, &frame);

        ssize_t bytes = write(sock, &frame, sizeof(frame));

        if (bytes != sizeof(frame)) {
            if (bytes < 0) {
                perror("write");
            } else {
                fprintf(stderr, "Incomplete frame write\n");
            }

            close(sock);
            return 1;
        }

        node->sent++;

        printf("ID=0x%03X Frame=%u Data=",
               node->can_id, node->sent);

        for (int i = 0; i < frame.can_dlc; i++) {
            printf("%02X", frame.data[i]);
        }

        printf("\n");

        // Advance the scheduled deadline, not current time
        if (!unthrottled) {
            node->next_send_ns += node->interval_ns;
        }

        if (node->sent == FRAMES_PER_NODE) {
            completed++;
        }
    }

    uint64_t end_ns = get_time_ns();

    double elapsed =
        (double)(end_ns - start_ns) / NS_PER_SEC;

    printf("\nTransmission complete:\n");

    for (int i = 0; i < num_nodes; i++) {
        printf("ID=0x%03X Target=%u fps Sent=%u\n",
               nodes[i].can_id,
               nodes[i].rate,
               nodes[i].sent);
    }

    printf("Elapsed: %.6f seconds\n", elapsed);

    close(sock);
    return 0;
}