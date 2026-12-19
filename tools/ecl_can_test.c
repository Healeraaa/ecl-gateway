/*
 * Basic /dev/ecl_can interface smoke test for step 4.1.
 *
 * Build from the project root:
 *   aarch64-buildroot-linux-gnu-gcc -Wall -I kernel/ecl_can \
 *       -o ecl_can_test tools/ecl_can_test.c
 */

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "ecl_can_uapi.h"

static int stats_are_zero(const struct ecl_can_stats *stats)
{
    const unsigned char *p = (const unsigned char *)stats;
    size_t i;

    for (i = 0; i < sizeof(*stats); i++) {
        if (p[i] != 0)
            return 0;
    }
    return 1;
}

int main(void)
{
    int fd;
    int ret;
    struct ecl_can_addr addr;
    struct ecl_can_stats stats;
    unsigned int value;
    char buf[8];
    struct pollfd pfd;

    fd = open("/dev/ecl_can", O_RDWR);
    if (fd < 0) {
        perror("open /dev/ecl_can");
        return 1;
    }

    memset(&addr, 0, sizeof(addr));
    ret = ioctl(fd, ECL_CAN_IOC_GET_CHANNEL, &addr);
    if (ret < 0 || addr.node != 0 || addr.session != 0) {
        fprintf(stderr, "GET_CHANNEL default failed: ret=%d errno=%d "
                "node=%u session=%u\n",
                ret, errno, addr.node, addr.session);
        close(fd);
        return 1;
    }
    printf("GET_CHANNEL default: node=%u session=%u\n",
           addr.node, addr.session);

    addr.node = 1;
    addr.session = 3;
    ret = ioctl(fd, ECL_CAN_IOC_SET_CHANNEL, &addr);
    if (ret < 0) {
        perror("SET_CHANNEL");
        close(fd);
        return 1;
    }

    memset(&addr, 0, sizeof(addr));
    ret = ioctl(fd, ECL_CAN_IOC_GET_CHANNEL, &addr);
    if (ret < 0 || addr.node != 1 || addr.session != 3) {
        fprintf(stderr, "GET_CHANNEL after set failed\n");
        close(fd);
        return 1;
    }
    printf("SET/GET_CHANNEL: node=%u session=%u\n",
           addr.node, addr.session);

    addr.node = ECL_CAN_MAX_NODES;
    addr.session = 0;
    errno = 0;
    ret = ioctl(fd, ECL_CAN_IOC_SET_CHANNEL, &addr);
    if (ret != -1 || errno != EINVAL) {
        fprintf(stderr, "invalid SET_CHANNEL was not rejected: "
                "ret=%d errno=%d\n", ret, errno);
        close(fd);
        return 1;
    }
    printf("invalid SET_CHANNEL rejected with EINVAL\n");

    memset(&stats, 0xA5, sizeof(stats));
    ret = ioctl(fd, ECL_CAN_IOC_GET_STATS, &stats);
    if (ret < 0 || !stats_are_zero(&stats)) {
        fprintf(stderr, "GET_STATS failed or not zero\n");
        close(fd);
        return 1;
    }
    printf("GET_STATS: zeroed\n");

    ret = ioctl(fd, ECL_CAN_IOC_RESET_STATS);
    if (ret < 0) {
        perror("RESET_STATS");
        close(fd);
        return 1;
    }

    value = ECL_CAN_DEFAULT_TIMEOUT_MS;
    if (ioctl(fd, ECL_CAN_IOC_SET_TIMEOUT, &value) < 0) {
        perror("SET_TIMEOUT");
        close(fd);
        return 1;
    }
    value = ECL_CAN_DEFAULT_WINDOW;
    if (ioctl(fd, ECL_CAN_IOC_SET_WINDOW, &value) < 0) {
        perror("SET_WINDOW");
        close(fd);
        return 1;
    }
    value = ECL_CAN_DEFAULT_MAX_RETRIES;
    if (ioctl(fd, ECL_CAN_IOC_SET_RETRIES, &value) < 0) {
        perror("SET_RETRIES");
        close(fd);
        return 1;
    }
    printf("SET_TIMEOUT/SET_WINDOW/SET_RETRIES: ok\n");

    errno = 0;
    ret = read(fd, buf, sizeof(buf));
    if (ret != -1 || errno != EAGAIN) {
        fprintf(stderr, "read should be EAGAIN: ret=%d errno=%d\n",
                ret, errno);
        close(fd);
        return 1;
    }
    errno = 0;
    ret = write(fd, buf, sizeof(buf));
    if (ret != -1 || errno != EAGAIN) {
        fprintf(stderr, "write should be EAGAIN: ret=%d errno=%d\n",
                ret, errno);
        close(fd);
        return 1;
    }

    pfd.fd = fd;
    pfd.events = POLLIN;
    pfd.revents = 0;
    errno = 0;
    ret = poll(&pfd, 1, 0);
    if (ret < 0 || ret != 0) {
        fprintf(stderr, "poll should return 0: ret=%d errno=%d\n",
                ret, errno);
        close(fd);
        return 1;
    }
    printf("read/write/poll basic behavior: EAGAIN/0\n");

    close(fd);
    printf("PASS\n");
    return 0;
}
