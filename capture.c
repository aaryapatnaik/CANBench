#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/socket.h>
#include <sys/ioctl.h>

#include <net/if.h>

#include <linux/can.h>
#include <linux/can/raw.h>

int main(void) {
    int sock;
    struct sockaddr_can addr;
    struct ifreq ifr;
    struct can_frame frame;

    // created can socket
    sock = socket(PF_CAN, SOCK_RAW, CAN_RAW);

    if (sock < 0) {
        perror("socket");
        return 1;
    }

    strcpy(ifr.ifr_name, "vcan0"); // copied vcan0 into ifr for easy identification

    // checking if theres an error
    // ioctl is used to control devices
    // returns -1 if theres an error and 0 if its fine
    if (ioctl(sock, SIOCGIFINDEX, &ifr) < 0) {
        perror("ioctl");
        close(sock);
        return 1;
    }

    memset(&addr, 0, sizeof(addr)); // setting every byte to 0 to erase leftover memory

    addr.can_family = AF_CAN;
    addr.can_ifindex = ifr.ifr_ifindex;

    // attach vcan to socket
    if (bind(sock, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("bind");
        close(sock);
        return 1;
    }

    printf("Listening on vcan0...\n");

    // getting can frames
    while (1) {
        ssize_t bytes_read = read(sock, &frame, sizeof(frame));

        if (bytes_read < 0) {
            perror("read");
            break;
        }

        printf("Received CAN frame!\n");
    }

    close(sock);

    return 0;
}