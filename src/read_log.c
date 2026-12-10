#include <stdio.h>
#include <stdint.h>
#include <linux/can.h>
#include <string.h>

struct log_record {
    uint64_t timestamp_ns;
    uint32_t can_id;
    uint32_t sequence;
    uint8_t dlc;
    uint8_t data[8];
};

int main(void) {
    FILE *log_file = fopen("can_log.bin", "rb");

    if (log_file == NULL) {
        perror("fopen");
        return 1;
    }

    struct log_record record;
    memset(&record, 0, sizeof(record));

    uint64_t previous_timestamp = 0;

    while (fread(&record, sizeof(record), 1, log_file) == 1) {
        printf("Sequence: %u Timestamp: %lu ns ID: 0x%X DLC: %u\n", record.sequence, record.timestamp_ns, record.can_id & CAN_EFF_MASK, record.dlc);
        
        printf("DATA:");
        for (int i = 0; i < record.dlc; i++) {
            printf(" %02X", record.data[i]);
        }
        printf("\n");

        if (previous_timestamp != 0) {
            uint64_t delta_ns = record.timestamp_ns - previous_timestamp;
            printf("Delta: %lu ns\n", delta_ns);
        }

        previous_timestamp = record.timestamp_ns;

        printf("\n");
    }

    if (ferror(log_file)) {
        perror("fread");
        fclose(log_file);
        return 1;
    }

    fclose(log_file);
    return 0;
}