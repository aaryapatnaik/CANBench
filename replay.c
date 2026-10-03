#include <string.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
#include <linux/can/raw.h>
#include <net/if.h>
#include <stdint.h>
#include <linux/can.h>
#include <sys/socket.h>
#include <stdio.h>

struct log_record {
    uint64_t timestamp_ns;
    uint32_t can_id;
    uint32_t sequence;
    uint8_t dlc;
    uint8_t data[8];
};

int main(int argc, char *argv[]) {
    printf("argc = %d\n", argc);

    for (int i = 0; i < argc; i++) {
        printf("argv[%d] = %s\n", i, argv[i]);
    }

    double speed = 1.0;

    if (argc == 3 && strcmp(argv[1], "--speed") == 0) {
        speed = atof(argv[2]);
    }

    if (speed <= 0) {
        printf("Speed must be greater than 0.\n");
        return 1;
    }

    printf("Replay speed: %.2fx\n", speed);

    FILE *log_file = fopen("can_log.bin", "rb");

    if (log_file == NULL) {
        perror("fopen");
        return 1;
    }

    int can_socket = socket(PF_CAN, SOCK_RAW, CAN_RAW);

    if (can_socket < 0) {
        perror("socket");
        fclose(log_file);
        return 1;
    }

    printf("CAN socket created successfully.\n");

    unsigned int ifindex = if_nametoindex("vcan0");

    if (ifindex == 0) {
        perror("if_nametoindex");
        fclose(log_file);
        return 1;
    }

    printf("vcan0 interface index: %u\n", ifindex);
    
    struct sockaddr_can addr;

    addr.can_family = AF_CAN;
    addr.can_ifindex = ifindex;

    if (bind(can_socket, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("bind");
        fclose(log_file);
        return 1;
    }

    printf("CAN socket bound to vcan0 successfully.\n");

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
            uint64_t delay_ns = (record.timestamp_ns - previous_timestamp) / speed;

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

    // printf("First record: seq=%u, ID=0x%X, DLC=%u\n", record.sequence, record.can_id & CAN_EFF_MASK, record.dlc);

    printf("First CAN frame replayed successfully.\n");

    fclose(log_file);
    close(can_socket);

    return 0;
}