
#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <time.h>
#include <unistd.h>

#include <sys/socket.h>
#include <net/if.h>
#include <linux/can.h>
#include <linux/can/raw.h>

int main(void)
{
    // 1. Create CAN socket
    int sock = socket(PF_CAN, SOCK_RAW, CAN_RAW);

    if (sock < 0) {
        perror("socket");
        return 1;
    }

    // 2. Find vcan0 interface
    unsigned int ifindex = if_nametoindex("vcan0");

    if (ifindex == 0) {
        perror("if_nametoindex");
        close(sock);
        return 1;
    }

    // 3. Bind socket to vcan0
    struct sockaddr_can addr = {0};
    addr.can_family = AF_CAN;
    addr.can_ifindex = ifindex;

    if (bind(sock, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("bind");
        close(sock);
        return 1;
    }

    // 4. Construct CAN frame
    struct can_frame frame = {0};

    frame.can_id = 0x123;
    frame.can_dlc = 8;

    for (int i = 0; i < 8; i++) {
        frame.data[i] = (uint8_t)(i + 1);
    }

    // 5. Transmit 10 frames
    for (int i = 0; i < 10; i++) {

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

        printf("Sent frame %d: ID=0x%03X DLC=%d\n",
               i + 1, frame.can_id, frame.can_dlc);

        struct timespec delay = {0, 100000000L};
        nanosleep(&delay, NULL);
    }

    close(sock);
    return 0;
}
