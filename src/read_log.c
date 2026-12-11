#include <inttypes.h>
#include <linux/can.h>
#include <stdio.h>
#include <string.h>

struct log_record {
    uint64_t timestamp_ns;
    uint32_t can_id;
    uint32_t sequence;
    uint8_t dlc;
    uint8_t data[8];
};

static void usage(FILE *out) {
    fputs("Usage: read_log [--input FILE]\n"
          "Print CAN frames and timestamp deltas from a CANBench log.\n"
          "  --input FILE  Read FILE (default: can_log.bin)\n"
          "  -h, --help    Show this help\n", out);
}

static int read_log(FILE *file, const char *path) {
    struct log_record record;
    uint64_t previous_timestamp = 0;

    for (;;) {
        size_t n = fread(&record, 1, sizeof(record), file);

        if (ferror(file)) {
            perror(path);
            return 1;
        }

        if (n == 0)
            break;

        if (n != sizeof(record)) {
            fprintf(stderr, "%s: truncated record (%zu of %zu bytes)\n",
                    path, n, sizeof(record));
            return 1;
        }

        if (record.dlc > sizeof(record.data)) {
            fprintf(stderr, "%s: invalid DLC %u at sequence %" PRIu32 "\n",
                    path, (unsigned)record.dlc, record.sequence);
            return 1;
        }

        printf("Sequence: %" PRIu32 " Timestamp: %" PRIu64
               " ns ID: 0x%" PRIX32 " DLC: %u\n",
               record.sequence, record.timestamp_ns,
               record.can_id & CAN_EFF_MASK, (unsigned)record.dlc);

        printf("DATA:");

        for (size_t i = 0; i < record.dlc; i++)
            printf(" %02X", (unsigned)record.data[i]);

        putchar('\n');

        if (previous_timestamp != 0)
            printf("Delta: %" PRIu64 " ns\n",
                   record.timestamp_ns - previous_timestamp);

        previous_timestamp = record.timestamp_ns;
        putchar('\n');
    }

    if (fflush(stdout) == EOF || ferror(stdout)) {
        fputs("read_log: failed to write output\n", stderr);
        return 1;
    }

    return 0;
}

int main(int argc, char **argv) {
    const char *path = "can_log.bin";

    if (argc == 2 && (!strcmp(argv[1], "-h") ||
                      !strcmp(argv[1], "--help"))) {
        usage(stdout);
        return 0;
    }

    if (argc != 1) {
        if (argc != 3 || strcmp(argv[1], "--input") ||
            !argv[2][0] || argv[2][0] == '-') {
            fputs("read_log: expected --input FILE or --help\n", stderr);
            usage(stderr);
            return 2;
        }

        path = argv[2];
    }

    FILE *file = fopen(path, "rb");

    if (!file) {
        perror(path);
        return 1;
    }

    int status = read_log(file, path);

    fclose(file);
    return status;
}