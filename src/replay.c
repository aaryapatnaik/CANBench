#include <errno.h>
#include <linux/can.h>
#include <linux/can/raw.h>
#include <math.h>
#include <net/if.h>
#include <stdint.h>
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
    fputs("Usage: replay [-i IFACE] [--input FILE] [--speed FACTOR]\n"
          "  -i, --interface IFACE  Send frames on IFACE (default: vcan0)\n"
          "      --input FILE       CANBench log (default: can_log.bin)\n"
          "      --speed FACTOR     Positive multiplier (default: 1, 2 = twice as fast)\n"
          "  -h, --help             Show this help\n", out);
}

int main(int argc, char **argv) {
    const char *iface = "vcan0";
    const char *input = "can_log.bin";
    double speed = 1.0;

    for (int i = 1; i < argc; i++) {
        const char *arg = argv[i];

        if (!strcmp(arg, "-h") || !strcmp(arg, "--help")) {
            usage(stdout);
            return 0;
        }

        int is_iface = !strcmp(arg, "-i") ||
                       !strcmp(arg, "--interface");

        if (!is_iface && strcmp(arg, "--input") &&
            strcmp(arg, "--speed")) {
            fprintf(stderr, "replay: unexpected argument '%s'\n", arg);
            usage(stderr);
            return 2;
        }

        if (++i == argc || !argv[i][0] ||
            (argv[i][0] == '-' && strcmp(arg, "--speed"))) {
            fprintf(stderr, "replay: %s requires a value\n", arg);
            return 2;
        }

        const char *value = argv[i];

        if (is_iface) {
            if (strlen(value) >= IFNAMSIZ) {
                fprintf(stderr,
                        "replay: interface name exceeds %d bytes\n",
                        IFNAMSIZ - 1);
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
                        "replay: invalid speed '%s', expected a positive finite number\n",
                        value);
                return 2;
            }
        }
    }

    FILE *log_file = fopen(input, "rb");

    if (!log_file) {
        perror(input);
        return 1;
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

        // Scale the original inter-frame timestamp delta.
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