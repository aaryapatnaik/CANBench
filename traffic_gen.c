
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
    PATTERN_ALTERNATE
} PayloadPattern;

typedef struct {
    uint32_t can_id;
    uint32_t rate;
    uint8_t dlc;
    PayloadPattern pattern;

    uint64_t interval_ns;
    uint64_t next_send_ns;
    uint32_t sent;
} NodeConfig;

// Get current monotonic time in nanoseconds
uint64_t get_time_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);

    return (uint64_t)ts.tv_sec * NS_PER_SEC + ts.tv_nsec;
}

// Convert a string into a node configuration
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
    node->sent = 0;
    node->next_send_ns = 0;

    if (strcmp(pattern, "fixed") == 0) {
        node->pattern = PATTERN_FIXED;
    } else if (strcmp(pattern, "counter") == 0) {
        node->pattern = PATTERN_COUNTER;
    } else if (strcmp(pattern, "alternate") == 0) {
        node->pattern = PATTERN_ALTERNATE;
    } else {
        return -1;
    }

    return 0;
}

// Construct payload based on the configured pattern
void build_frame(const NodeConfig *node, struct can_frame *frame)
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
        }
    }
}

int main(int argc, char *argv[])
{
    if (argc < 2 || argc > MAX_NODES + 1) {
        fprintf(stderr,
            "Usage: %s ID:RATE:DLC:PATTERN [...]\n"
            "Patterns: fixed, counter, alternate\n",
            argv[0]);
        return 1;
    }

    int num_nodes = argc - 1;
    NodeConfig nodes[MAX_NODES] = {0};

    for (int i = 0; i < num_nodes; i++) {
        if (parse_node(argv[i + 1], &nodes[i]) < 0) {
            fprintf(stderr, "Invalid node: %s\n", argv[i + 1]);
            return 1;
        }
    }

    // Open CAN socket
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

    printf("Starting %d simulated CAN nodes\n", num_nodes);

    int completed = 0;

    while (completed < num_nodes) {
        int selected = -1;

        // Find the node with the earliest send deadline
        for (int i = 0; i < num_nodes; i++) {
            if (nodes[i].sent >= FRAMES_PER_NODE) {
                continue;
            }

            if (selected == -1 ||
                nodes[i].next_send_ns < nodes[selected].next_send_ns) {
                selected = i;
            }
        }

        if (selected == -1) {
            break;
        }

        NodeConfig *node = &nodes[selected];

        // Wait until the node is due
        uint64_t now = get_time_ns();

        if (now < node->next_send_ns) {
            uint64_t remaining = node->next_send_ns - now;

            struct timespec delay = {
                .tv_sec = (time_t)(remaining / NS_PER_SEC),
                .tv_nsec = (long)(remaining % NS_PER_SEC)
            };

            while (nanosleep(&delay, &delay) < 0 &&
                   errno == EINTR) {
                // Continue waiting after interruption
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

        printf("ID=0x%03X Frame=%u DLC=%u\n",
               node->can_id, node->sent, node->dlc);

        // Temporary relative scheduling
        node->next_send_ns = get_time_ns() + node->interval_ns;

        if (node->sent == FRAMES_PER_NODE) {
            completed++;
        }
    }

    printf("\nTransmission complete:\n");

    for (int i = 0; i < num_nodes; i++) {
        printf("ID=0x%03X Target=%u fps Sent=%u\n",
               nodes[i].can_id,
               nodes[i].rate,
               nodes[i].sent);
    }

    close(sock);
    return 0;
}
