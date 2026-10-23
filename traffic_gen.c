
#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <errno.h>
#include <limits.h>

#include <sys/socket.h>
#include <net/if.h>
#include <linux/can.h>
#include <linux/can/raw.h>

#define MAX_NODES 32
#define FRAMES_PER_NODE 10
#define NS_PER_SEC 1000000000ULL
#define NS_PER_MS 1000000ULL
#define NS_PER_US 1000ULL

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
    uint32_t jitter_state;

    uint64_t interval_ns;
    uint64_t nominal_ns;
    uint64_t next_send_ns;

    uint32_t sent;
    uint64_t skipped;

    int has_silence;
    uint64_t silent_start_ns;
    uint64_t silent_end_ns;
} NodeConfig;

// Read current monotonic time
uint64_t get_time_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);

    return (uint64_t)ts.tv_sec * NS_PER_SEC + ts.tv_nsec;
}

// Deterministic xorshift32 PRNG
uint32_t prng_next(uint32_t *state)
{
    uint32_t x = *state;

    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;

    *state = x;
    return x;
}

// Derive an independent nonzero PRNG state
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

// Parse an unsigned 32-bit decimal number
int parse_u32(const char *str, uint32_t *value)
{
    char *end;
    errno = 0;

    if (*str == '\0' || *str == '-') {
        return -1;
    }

    unsigned long result = strtoul(str, &end, 10);

    if (errno != 0 || *end != '\0' || result > UINT32_MAX) {
        return -1;
    }

    *value = (uint32_t)result;
    return 0;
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

// Parse silent window: ID:START_MS:DURATION_MS
int parse_silence(const char *arg,
                  uint32_t *id,
                  uint32_t *start_ms,
                  uint32_t *duration_ms)
{
    unsigned int parsed_id, start, duration;
    char extra;

    if (sscanf(arg, "%x:%u:%u%c",
               &parsed_id, &start, &duration, &extra) != 3) {
        return -1;
    }

    if (parsed_id > 0x7FF || duration == 0) {
        return -1;
    }

    *id = parsed_id;
    *start_ms = start;
    *duration_ms = duration;
    return 0;
}

// Construct CAN payload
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
                frame->data[i] =
                    (node->sent % 2 == 0) ? 0xAA : 0x55;
                break;

            case PATTERN_RANDOM:
                frame->data[i] =
                    (uint8_t)prng_next(&node->rng_state);
                break;
        }
    }
}

// Sleep until an absolute deadline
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

// Apply deterministic jitter to a scheduled deadline
uint64_t jittered_deadline(NodeConfig *node,
                           uint64_t start_ns,
                           uint32_t jitter_us)
{
    if (jitter_us == 0) {
        return node->nominal_ns;
    }

    uint32_t range = 2 * jitter_us + 1;
    uint32_t random_value = prng_next(&node->jitter_state);

    int64_t offset_us =
        (int64_t)(random_value % range) - jitter_us;

    int64_t offset_ns = offset_us * (int64_t)NS_PER_US;

    uint64_t deadline;

    if (offset_ns < 0) {
        uint64_t magnitude = (uint64_t)(-offset_ns);

        if (node->nominal_ns < start_ns ||
            node->nominal_ns - start_ns < magnitude) {
            deadline = start_ns;
        } else {
            deadline = node->nominal_ns - magnitude;
        }
    } else {
        deadline = node->nominal_ns + (uint64_t)offset_ns;
    }

    return deadline;
}

// Check whether a scheduled slot is inside silence window
int is_silent(const NodeConfig *node, uint64_t start_ns)
{
    if (!node->has_silence) {
        return 0;
    }

    uint64_t elapsed_ns = node->nominal_ns - start_ns;

    return elapsed_ns >= node->silent_start_ns &&
           elapsed_ns < node->silent_end_ns;
}

// Advance to next valid transmission slot
void advance_node(NodeConfig *node,
                  uint64_t start_ns,
                  uint32_t jitter_us)
{
    while (1) {
        node->nominal_ns += node->interval_ns;

        if (is_silent(node, start_ns)) {
            node->skipped++;
            continue;
        }

        node->next_send_ns =
            jittered_deadline(node, start_ns, jitter_us);
        return;
    }
}

int main(int argc, char *argv[])
{
    NodeConfig nodes[MAX_NODES] = {0};
    int num_nodes = 0;

    uint32_t seed = 1;
    uint32_t jitter_us = 0;
    int unthrottled = 0;

    uint32_t silent_id = 0;
    uint32_t silent_start_ms = 0;
    uint32_t silent_duration_ms = 0;
    int silence_requested = 0;

    // Parse CLI arguments
    for (int i = 1; i < argc; i++) {

        if (strcmp(argv[i], "--seed") == 0) {
            if (++i >= argc ||
                parse_u32(argv[i], &seed) < 0) {
                fprintf(stderr, "Invalid seed\n");
                return 1;
            }

        } else if (strcmp(argv[i], "--jitter-us") == 0) {
            if (++i >= argc ||
                parse_u32(argv[i], &jitter_us) < 0 ||
                jitter_us > 1000000) {
                fprintf(stderr, "Invalid jitter value\n");
                return 1;
            }

        } else if (strcmp(argv[i], "--silent") == 0) {
            if (++i >= argc || silence_requested ||
                parse_silence(argv[i],
                              &silent_id,
                              &silent_start_ms,
                              &silent_duration_ms) < 0) {
                fprintf(stderr, "Invalid silence configuration\n");
                return 1;
            }

            silence_requested = 1;

        } else if (strcmp(argv[i], "--unthrottled") == 0) {
            unthrottled = 1;

        } else {
            if (num_nodes >= MAX_NODES ||
                parse_node(argv[i], &nodes[num_nodes]) < 0) {
                fprintf(stderr, "Invalid node: %s\n", argv[i]);
                return 1;
            }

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
            "Usage: %s [--seed N] [--jitter-us N] "
            "[--silent ID:START_MS:DURATION_MS] "
            "[--unthrottled] ID:RATE:DLC:PATTERN [...]\n",
            argv[0]);
        return 1;
    }

    if (unthrottled && (jitter_us > 0 || silence_requested)) {
        fprintf(stderr,
            "Jitter and silence require paced mode\n");
        return 1;
    }

    // Configure each node
    int silent_found = 0;

    for (int i = 0; i < num_nodes; i++) {
        NodeConfig *node = &nodes[i];

        node->rng_state =
            make_node_seed(seed, node->can_id);

        node->jitter_state =
            make_node_seed(seed ^ 0xA5A5A5A5u,
                           node->can_id);

        // Keep scheduled slots in their original order
        if ((uint64_t)jitter_us * 2 * NS_PER_US >=
            node->interval_ns) {
            fprintf(stderr,
                "Jitter too large for ID=0x%03X\n",
                node->can_id);
            return 1;
        }

        if (silence_requested && node->can_id == silent_id) {
            node->has_silence = 1;

            node->silent_start_ns =
                (uint64_t)silent_start_ms * NS_PER_MS;

            node->silent_end_ns =
                ((uint64_t)silent_start_ms +
                 silent_duration_ms) * NS_PER_MS;

            silent_found = 1;
        }
    }

    if (silence_requested && !silent_found) {
        fprintf(stderr, "Silent CAN ID not configured\n");
        return 1;
    }

    // Create SocketCAN socket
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
        nodes[i].nominal_ns = start_ns;

        nodes[i].next_send_ns =
            jittered_deadline(&nodes[i], start_ns, jitter_us);
    }

    printf("Starting %d CAN nodes (seed=%u, mode=%s)\n",
           num_nodes, seed,
           unthrottled ? "unthrottled" : "paced");

    if (jitter_us > 0) {
        printf("Jitter: +/- %u us\n", jitter_us);
    }

    if (silence_requested) {
        printf("Silent ID=0x%03X from %u ms to %llu ms\n",
               silent_id, silent_start_ms,
               (unsigned long long)silent_start_ms +
               silent_duration_ms);
    }

    int completed = 0;
    int round_robin = 0;

    while (completed < num_nodes) {
        int selected = -1;

        if (unthrottled) {
            for (int j = 0; j < num_nodes; j++) {
                int i = (round_robin + j) % num_nodes;

                if (nodes[i].sent < FRAMES_PER_NODE) {
                    selected = i;
                    round_robin = (i + 1) % num_nodes;
                    break;
                }
            }
        } else {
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
                fprintf(stderr, "Incomplete CAN frame write\n");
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

        if (!unthrottled) {
            advance_node(node, start_ns, jitter_us);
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
        printf("ID=0x%03X Target=%u fps Sent=%u Skipped=%llu\n",
               nodes[i].can_id,
               nodes[i].rate,
               nodes[i].sent,
               (unsigned long long)nodes[i].skipped);
    }

    printf("Elapsed: %.6f seconds\n", elapsed);

    close(sock);
    return 0;
}