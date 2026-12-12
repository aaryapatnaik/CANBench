#include <linux/can.h>
#include <linux/can/raw.h>
#include <net/if.h>
#include <stdint.h>
#include <stdio.h>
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
    fputs("Usage: capture [-i IFACE] [-o FILE]\n"
          "  -i, --interface IFACE  CAN interface (default: vcan0)\n"
          "  -o, --output FILE      Overwrite binary log (default: can_log.bin)\n"
          "  -h, --help             Show this help\n"
          "Press Ctrl+C to stop.\n", out);
}

int main(int argc, char **argv) {
    const char *iface = "vcan0";
    const char *output = "can_log.bin";

    for (int i = 1; i < argc; i++) {
        const char *arg = argv[i];

        if (!strcmp(arg, "-h") || !strcmp(arg, "--help")) {
            usage(stdout);
            return 0;
        }

        int is_iface = !strcmp(arg, "-i") ||
                       !strcmp(arg, "--interface");

        if (!is_iface && strcmp(arg, "-o") &&
            strcmp(arg, "--output")) {
            fprintf(stderr, "capture: unexpected argument '%s'\n", arg);
            usage(stderr);
            return 2;
        }

        if (++i == argc || !argv[i][0] || argv[i][0] == '-') {
            fprintf(stderr, "capture: %s requires a value\n", arg);
            return 2;
        }

        if (is_iface)
            iface = argv[i];
        else
            output = argv[i];
    }

    if (strlen(iface) >= IFNAMSIZ) {
        fprintf(stderr, "capture: interface name exceeds %d bytes\n",
                IFNAMSIZ - 1);
        return 2;
    }

    unsigned index = if_nametoindex(iface);

    if (!index) {
        perror(iface);
        return 1;
    }

    int sock = socket(PF_CAN, SOCK_RAW, CAN_RAW);

    if (sock < 0) {
        perror("socket");
        return 1;
    }

    struct sockaddr_can addr = {
        .can_family = AF_CAN,
        .can_ifindex = (int)index
    };

    if (bind(sock, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror(iface);
        close(sock);
        return 1;
    }

    // Open only after binding so a bad interface cannot truncate an old log.
    FILE *log_file = fopen(output, "wb");

    if (!log_file) {
        perror(output);
        close(sock);
        return 1;
    }

    struct can_frame frame;
    uint32_t sequence = 0;

    printf("Listening on %s...\n", iface);

    while (1) {
        ssize_t bytes_read = read(sock, &frame, sizeof(frame));

        if (bytes_read < 0) {
            perror("read");
            break;
        }

        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);

        struct log_record record;
        record.timestamp_ns = (uint64_t)ts.tv_sec * 1000000000ULL
                            + (uint64_t)ts.tv_nsec;
        record.can_id = frame.can_id;
        record.sequence = sequence++;
        record.dlc = frame.can_dlc;
        memcpy(record.data, frame.data, 8);

        size_t written = fwrite(&record, sizeof(record), 1, log_file);

        if (written != 1) {
            perror("fwrite");
            break;
        }

        fflush(log_file);

        printf("[%ld.%09ld] ID: 0x%X DLC: %d DATA:",
               ts.tv_sec, ts.tv_nsec,
               frame.can_id & CAN_EFF_MASK, frame.can_dlc);

        for (int i = 0; i < frame.can_dlc; i++)
            printf(" %02X", frame.data[i]);

        printf("\n");
    }

    // Only read or write errors break the loop.
    fclose(log_file);
    close(sock);
    return 1;
}