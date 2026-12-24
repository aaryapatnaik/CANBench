#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <inttypes.h>
#include <linux/can.h>
#include <linux/can/raw.h>
#include <math.h>
#include <net/if.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

struct log_record {
    uint64_t timestamp_ns;
    uint32_t can_id;
    uint32_t sequence;
    uint8_t dlc;
    uint8_t data[8];
};

static void usage(FILE *out) {
    fputs("Usage: replay [-i IFACE] [--input FILE] [--speed FACTOR] [--check]\n"
          "  -i, --interface IFACE  CAN interface (default: vcan0)\n"
          "      --input FILE       Completed capture (default: can_log.bin)\n"
          "      --speed FACTOR     Positive multiplier (default: 1)\n"
          "      --check            Validate without sending frames\n"
          "  -h, --help             Show help\n", out);
}

/* Validate a completed log before opening the CAN socket.
 * The input must remain unchanged for the entire replay. */
static int validate(FILE *file, const char *path,
                    double speed, uint64_t *count) {
    struct log_record r;
    uint64_t prev = 0;
    *count = 0;

    for (;;) {
        size_t n = fread(&r, 1, sizeof(r), file);

        if (ferror(file)) {
            perror(path);
            return 1;
        }

        if (n == 0)
            break;

        ++*count;

        const char *error = NULL;

        if (n != sizeof(r))
            error = "truncated record";
        else if (r.dlc > sizeof(r.data))
            error = "DLC exceeds 8";
        else if (r.timestamp_ns < prev)
            error = "timestamp moved backwards";
        else if (prev && (r.timestamp_ns - prev) / speed >= 0x1p64)
            error = "scaled delay exceeds uint64_t range";

        if (error) {
            fprintf(stderr,
                    "%s: record %" PRIu64 ": %s\n",
                    path, *count, error);
            return 1;
        }

        prev = r.timestamp_ns;
    }

    if (fseek(file, 0, SEEK_SET) != 0) {
        perror(path);
        return 1;
    }

    return 0;
}

int main(int argc, char **argv) {
    const char *iface = "vcan0";
    const char *input = "can_log.bin";
    double speed = 1.0;
    int check = 0;

    for (int i = 1; i < argc; i++) {
        const char *arg = argv[i];

        if (!strcmp(arg, "-h") || !strcmp(arg, "--help")) {
            usage(stdout);
            return 0;
        }

        if (!strcmp(arg, "--check")) {
            check = 1;
            continue;
        }

        int is_iface = !strcmp(arg, "-i") ||
                       !strcmp(arg, "--interface");

        if (!is_iface && strcmp(arg, "--input") &&
            strcmp(arg, "--speed")) {
            fprintf(stderr,
                    "replay: unexpected argument '%s'\n", arg);
            usage(stderr);
            return 2;
        }

        if (++i == argc || !argv[i][0] ||
            (argv[i][0] == '-' && strcmp(arg, "--speed"))) {
            fprintf(stderr,
                    "replay: %s requires a value\n", arg);
            return 2;
        }

        const char *value = argv[i];

        if (is_iface) {
            if (strlen(value) >= IF_NAMESIZE) {
                fprintf(stderr,
                        "replay: interface name exceeds %d bytes\n",
                        IF_NAMESIZE - 1);
                return 2;
            }

            iface = value;

        } else if (!strcmp(arg, "--input")) {
            input = value;

        } else {
            char *end;
            errno = 0;

            speed = strtod(value, &end);

            if (errno || end == value || *end ||
                !isfinite(speed) || speed <= 0) {
                fprintf(stderr,
                        "replay: invalid speed '%s'\n", value);
                return 2;
            }
        }
    }

    FILE *log_file = fopen(input, "rb");

    if (!log_file) {
        perror(input);
        return 1;
    }

    uint64_t count;

    if (validate(log_file, input, speed, &count)) {
        fclose(log_file);
        return 1;
    }

    if (check) {
        printf("Validated %" PRIu64 " records\n", count);
        fclose(log_file);
        return 0;
    }

    unsigned int ifindex = if_nametoindex(iface);

    if (!ifindex) {
        perror(iface);
        fclose(log_file);
        return 1;
    }

    int can_socket = socket(PF_CAN, SOCK_RAW, CAN_RAW);

    if (can_socket < 0) {
        perror("socket");
        fclose(log_file);
        return 1;
    }

    struct sockaddr_can addr = {
        .can_family = AF_CAN,
        .can_ifindex = (int)ifindex
    };

    if (bind(can_socket, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror(iface);
        close(can_socket);
        fclose(log_file);
        return 1;
    }

    printf("Replaying %s on %s at %.6gx\n", input, iface, speed);

    struct log_record record;
    uint64_t previous_timestamp = 0;

    while (fread(&record, sizeof(record), 1, log_file) == 1) {
        printf("Read sequence %u\n", record.sequence);

        struct can_frame frame;

        frame.can_id = record.can_id;
        frame.can_dlc = record.dlc;

        for (int i = 0; i < record.dlc; i++) {
            frame.data[i] = record.data[i];
        }

        if (previous_timestamp != 0) {
            uint64_t delay_ns =
                (record.timestamp_ns - previous_timestamp) / speed;

            struct timespec delay;

            delay.tv_sec = delay_ns / 1000000000ULL;
            delay.tv_nsec = delay_ns % 1000000000ULL;

            printf("Delay: %lu ns\n", delay_ns);

            nanosleep(&delay, NULL);
        }

        if (write(can_socket, &frame, sizeof(frame)) != sizeof(frame)) {
            perror("write");
            fclose(log_file);
            close(can_socket);
            return 1;
        }

        previous_timestamp = record.timestamp_ns;
    }

    int status = ferror(log_file) ? 1 : 0;

    if (status)
        perror(input);
    else
        printf("Replay complete.\n");

    fclose(log_file);
    close(can_socket);

    return status;
}