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

    uint64_t attempts;
    uint64_t sent;
    uint64_t skipped;
    uint64_t send_errors;
    uint64_t enobufs;

    int has_silence;
    uint64_t silent_start_ns;
    uint64_t silent_end_ns;
} NodeConfig;

// Get monotonic time in nanoseconds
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

static void usage(FILE *out)
{
    fputs("Usage: traffic_gen [OPTIONS] ID:RATE:DLC:PATTERN [...]\n"
          "Generate Classic CAN frames for 1 to 32 distinct nodes.\n"
          "  ID       Hexadecimal, 0x000 through 0x7FF (0x prefix optional)\n"
          "  RATE     Decimal frames per second, 1 to 1000000\n"
          "  DLC      Payload bytes, 0 to 8\n"
          "  PATTERN  fixed, counter, alternate, random\n\n"
          "  -i, --interface IFACE  SocketCAN interface (default: vcan0)\n"
          "      --seed N           Unsigned 32-bit seed (default: 1)\n"
          "      --count N          Positive attempts per node (default: 10)\n"
          "      --duration SEC     Positive whole seconds instead of --count\n"
          "      --jitter-us N      Maximum jitter in us (default: 0, max: 1000000)\n"
          "                         Must be less than half each node's period.\n"
          "      --silent ID:START_MS:DURATION_MS  One silence window, duration > 0\n"
          "      --unthrottled      Ignore rates, disable pacing (no jitter or silence)\n"
          "  -q, --quiet            Suppress frame lines, retain summary\n"
          "  -h, --help             Print this help and exit\n\n"
          "Example: traffic_gen -i vcan0 --seed 12345 --count 10 0x123:100:8:counter\n",
          out);
}

// Parse one field without accepting signs, whitespace or integer overflow.
static int parse_field(const char **cursor, int base, char separator,
                       uint32_t *value)
{
    const char *s = *cursor;
    const char *digits = base == 16 ? "0123456789abcdefABCDEF" : "0123456789";
    if (!*s || !strchr(digits, *s)) {
        return -1;
    }

    char *end;
    errno = 0;
    unsigned long result = strtoul(s, &end, base);
    if (errno || result > UINT32_MAX || *end != separator) {
        return -1;
    }

    *value = (uint32_t)result;
    *cursor = separator ? end + 1 : end;
    return 0;
}

static int parse_u32(const char *str, uint32_t *value)
{
    return parse_field(&str, 10, '\0', value);
}

static int parse_node(const char *arg, NodeConfig *node)
{
    uint32_t id, rate, dlc;
    if (parse_field(&arg, 16, ':', &id) ||
        parse_field(&arg, 10, ':', &rate) ||
        parse_field(&arg, 10, ':', &dlc) ||
        id > CAN_SFF_MASK || !rate || rate > 1000000 || dlc > 8) {
        return -1;
    }

    const char *pattern = arg;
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

// Parse ID:START_MS:DURATION_MS
int parse_silence(const char *arg,
                  uint32_t *id,
                  uint32_t *start_ms,
                  uint32_t *duration_ms)
{
    if (parse_field(&arg, 16, ':', id) ||
        parse_field(&arg, 10, ':', start_ms) ||
        parse_u32(arg, duration_ms) ||
        *id > CAN_SFF_MASK || !*duration_ms) {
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
                frame->data[i] = (uint8_t)node->attempts;
                break;

            case PATTERN_ALTERNATE:
                frame->data[i] =
                    (node->attempts % 2 == 0) ? 0xAA : 0x55;
                break;

            case PATTERN_RANDOM:
                frame->data[i] =
                    (uint8_t)prng_next(&node->rng_state);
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

// Apply deterministic jitter to a deadline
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

    if (offset_ns < 0) {
        uint64_t magnitude = (uint64_t)(-offset_ns);

        if (node->nominal_ns - start_ns < magnitude) {
            return start_ns;
        }

        return node->nominal_ns - magnitude;
    }

    return node->nominal_ns + (uint64_t)offset_ns;
}

// Prepare a node's next eligible scheduled transmission
void schedule_node(NodeConfig *node,
                   uint64_t start_ns,
                   uint64_t end_deadline_ns,
                   uint32_t jitter_us)
{
    // Skip silent slots without looping through every slot
    if (node->has_silence) {
        uint64_t offset = node->nominal_ns - start_ns;

        if (offset >= node->silent_start_ns &&
            offset < node->silent_end_ns) {

            uint64_t remaining =
                node->silent_end_ns - offset;

            uint64_t slots =
                1 + (remaining - 1) / node->interval_ns;

            // Do not count slots beyond a duration limit
            if (end_deadline_ns != 0) {
                uint64_t end_offset =
                    end_deadline_ns - start_ns;

                if (offset >= end_offset) {
                    slots = 0;
                } else {
                    uint64_t available =
                        1 + (end_offset - offset - 1)
                            / node->interval_ns;

                    if (slots > available) {
                        slots = available;
                    }
                }
            }

            node->skipped += slots;
            node->nominal_ns +=
                slots * node->interval_ns;
        }
    }

    if (end_deadline_ns != 0 &&
        node->nominal_ns >= end_deadline_ns) {
        node->next_send_ns = UINT64_MAX;
        return;
    }

    node->next_send_ns =
        jittered_deadline(node, start_ns, jitter_us);
}

int main(int argc, char *argv[])
{
    NodeConfig nodes[MAX_NODES] = {0};
    int num_nodes = 0;

    uint32_t seed = 1;
    uint32_t jitter_us = 0;
    uint32_t count = 10;
    uint32_t duration = 0;

    int unthrottled = 0;
    int quiet = 0;
    int count_specified = 0;
    int duration_specified = 0;

    uint32_t silent_id = 0;
    uint32_t silent_start_ms = 0;
    uint32_t silent_duration_ms = 0;
    int silence_requested = 0;

    const char *iface = "vcan0";

    // Parse command-line arguments
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) {
            usage(stdout);
            return 0;
        } else if (!strcmp(argv[i], "--interface") || !strcmp(argv[i], "-i")) {
            if (++i >= argc || !argv[i][0] || argv[i][0] == '-' ||
                strlen(argv[i]) >= IF_NAMESIZE) {
                fprintf(stderr, "Expected interface name of 1 to %d bytes\n",
                        IF_NAMESIZE - 1);
                return 2;
            }
            iface = argv[i];
        } else if (strcmp(argv[i], "--seed") == 0) {
            if (++i >= argc ||
                parse_u32(argv[i], &seed) < 0) {
                fprintf(stderr, "--seed requires an unsigned 32-bit integer\n");
                return 2;
            }

        } else if (strcmp(argv[i], "--jitter-us") == 0) {
            if (++i >= argc ||
                parse_u32(argv[i], &jitter_us) < 0 ||
                jitter_us > 1000000) {
                fprintf(stderr, "--jitter-us requires an integer from 0 to 1000000\n");
                return 2;
            }

        } else if (strcmp(argv[i], "--silent") == 0) {
            if (++i >= argc || silence_requested ||
                parse_silence(argv[i],
                              &silent_id,
                              &silent_start_ms,
                              &silent_duration_ms) < 0) {
                fprintf(stderr,
                        "Expected one --silent ID:START_MS:DURATION_MS with positive duration\n");
                return 2;
            }

            silence_requested = 1;

        } else if (strcmp(argv[i], "--count") == 0) {
            if (++i >= argc ||
                parse_u32(argv[i], &count) < 0 ||
                count == 0) {
                fprintf(stderr, "--count requires a positive integer\n");
                return 2;
            }

            count_specified = 1;

        } else if (strcmp(argv[i], "--duration") == 0) {
            if (++i >= argc ||
                parse_u32(argv[i], &duration) < 0 ||
                duration == 0) {
                fprintf(stderr, "--duration requires positive whole seconds\n");
                return 2;
            }

            duration_specified = 1;

        } else if (!strcmp(argv[i], "--quiet") || !strcmp(argv[i], "-q")) {
            quiet = 1;

        } else if (strcmp(argv[i], "--unthrottled") == 0) {
            unthrottled = 1;

        } else if (argv[i][0] == '-') {
            fprintf(stderr, "Unknown option: %s (see --help)\n", argv[i]);
            return 2;
        } else {
            if (num_nodes >= MAX_NODES) {
                fprintf(stderr, "At most %d nodes are supported\n", MAX_NODES);
                return 2;
            }

            if (parse_node(argv[i], &nodes[num_nodes]) < 0) {
                fprintf(stderr, "Invalid node: %s (expected ID:RATE:DLC:PATTERN, see --help)\n", argv[i]);
                return 2;
            }

            // Reject duplicate CAN IDs
            for (int j = 0; j < num_nodes; j++) {
                if (nodes[j].can_id == nodes[num_nodes].can_id) {
                    fprintf(stderr, "Duplicate CAN ID\n");
                    return 2;
                }
            }

            num_nodes++;
        }
    }

    if (num_nodes == 0) {
        usage(stderr);
        return 2;
    }

    if (count_specified && duration_specified) {
        fprintf(stderr,
                "Use --count or --duration, not both\n");
        return 2;
    }

    if (unthrottled && (jitter_us > 0 || silence_requested)) {
        fprintf(stderr,
                "Jitter and silence require paced mode\n");
        return 2;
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

        if ((uint64_t)jitter_us * 2 * NS_PER_US >=
            node->interval_ns) {
            fprintf(stderr,
                    "Jitter too large for ID=0x%03X\n",
                    node->can_id);
            return 2;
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
        return 2;
    }

    // Create SocketCAN socket
    int sock = socket(PF_CAN, SOCK_RAW, CAN_RAW);

    if (sock < 0) {
        perror("socket");
        return 1;
    }

    unsigned int ifindex = if_nametoindex(iface);

    if (ifindex == 0) {
        perror(iface);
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
    uint64_t end_deadline_ns = 0;

    if (duration_specified) {
        end_deadline_ns =
            start_ns + (uint64_t)duration * NS_PER_SEC;
    }

    // Initialize scheduled deadlines
    for (int i = 0; i < num_nodes; i++) {
        nodes[i].nominal_ns = start_ns;

        if (!unthrottled) {
            schedule_node(&nodes[i], start_ns,
                          end_deadline_ns, jitter_us);
        }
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

    int round_robin = 0;

    // Main transmission loop
    while (1) {
        int selected = -1;

        if (duration_specified &&
            get_time_ns() >= end_deadline_ns) {
            break;
        }

        if (unthrottled) {
            // Rotate fairly between nodes
            for (int j = 0; j < num_nodes; j++) {
                int i = (round_robin + j) % num_nodes;

                if (!duration_specified &&
                    nodes[i].attempts >= count) {
                    continue;
                }

                selected = i;
                round_robin = (i + 1) % num_nodes;
                break;
            }

        } else {
            // Select earliest scheduled deadline
            for (int i = 0; i < num_nodes; i++) {
                if (!duration_specified &&
                    nodes[i].attempts >= count) {
                    continue;
                }

                if (nodes[i].next_send_ns == UINT64_MAX) {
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
            if (duration_specified &&
                node->next_send_ns >= end_deadline_ns) {
                if (sleep_until_ns(end_deadline_ns) < 0) {
                    close(sock);
                    return 1;
                }
                break;
            }

            if (sleep_until_ns(node->next_send_ns) < 0) {
                close(sock);
                return 1;
            }

            if (duration_specified &&
                get_time_ns() >= end_deadline_ns) {
                break;
            }
        }

        struct can_frame frame;
        build_frame(node, &frame);

        // Nonblocking send to observe send-buffer congestion
        ssize_t bytes = send(
            sock, &frame, sizeof(frame), MSG_DONTWAIT
        );

        node->attempts++;

        if (bytes == sizeof(frame)) {
            node->sent++;

            if (!quiet) {
                printf("ID=0x%03X Frame=%llu Data=",
                       node->can_id,
                       (unsigned long long)node->attempts);

                for (int j = 0; j < frame.can_dlc; j++) {
                    printf("%02X", frame.data[j]);
                }

                printf("\n");
            }

        } else {
            node->send_errors++;

            if (bytes < 0 && errno == ENOBUFS) {
                node->enobufs++;
            }

            if (bytes < 0 && errno != ENOBUFS &&
                errno != EAGAIN && errno != EWOULDBLOCK) {
                perror("send");
            }
        }

        // Advance scheduled slot regardless of send success
        if (!unthrottled) {
            node->nominal_ns += node->interval_ns;

            schedule_node(node, start_ns,
                          end_deadline_ns, jitter_us);
        }
    }

    uint64_t end_ns = get_time_ns();

    double elapsed =
        (double)(end_ns - start_ns) / NS_PER_SEC;

    uint64_t total_sent = 0;
    uint64_t total_errors = 0;
    uint64_t total_enobufs = 0;

    printf("\nTransmission complete:\n");
    printf("Mode: %s\n",
           unthrottled ? "unthrottled" : "paced");
    printf("Elapsed: %.6f seconds\n", elapsed);

    for (int i = 0; i < num_nodes; i++) {
        NodeConfig *node = &nodes[i];

        double achieved =
            elapsed > 0 ? node->sent / elapsed : 0.0;

        printf("\nID=0x%03X\n", node->can_id);
        printf("  Target:      %u fps\n", node->rate);
        printf("  Achieved:    %.2f fps\n", achieved);
        printf("  Attempts:    %llu\n",
               (unsigned long long)node->attempts);
        printf("  Sent:        %llu\n",
               (unsigned long long)node->sent);
        printf("  Skipped:     %llu\n",
               (unsigned long long)node->skipped);
        printf("  Errors:      %llu\n",
               (unsigned long long)node->send_errors);
        printf("  ENOBUFS:     %llu\n",
               (unsigned long long)node->enobufs);

        total_sent += node->sent;
        total_errors += node->send_errors;
        total_enobufs += node->enobufs;
    }

    printf("\nTOTAL:\n");
    printf("  Frames sent: %llu\n",
           (unsigned long long)total_sent);
    printf("  Throughput:  %.2f fps\n",
           elapsed > 0 ? total_sent / elapsed : 0.0);
    printf("  Send errors: %llu\n",
           (unsigned long long)total_errors);
    printf("  ENOBUFS:     %llu\n",
           (unsigned long long)total_enobufs);

    close(sock);
    return 0;
}