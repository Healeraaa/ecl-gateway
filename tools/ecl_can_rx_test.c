/*
 * Node-to-host read test for /dev/ecl_can.
 *
 * Usage:
 *   ecl_can_rx_test [node] [session] [expected_len] [wait_ms] [mode] [window]
 *
 * mode:
 *   full      wait for one message and read it (default)
 *   block     call read immediately and let read block for the message
 *   short     first read with expected_len - 1 bytes, expect -EMSGSIZE,
 *             then read the full message
 *   nonblock  first read in O_NONBLOCK mode, expect -EAGAIN while empty,
 *             then wait and read the full message
 */

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "ecl_can_uapi.h"

static unsigned int crc32_ieee(const unsigned char *data, size_t length)
{
    unsigned int crc = 0xFFFFFFFFu;
    size_t i;
    int bit;

    for (i = 0; i < length; i++)
    {
        crc ^= data[i];
        for (bit = 0; bit < 8; bit++)
            crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
    }
    return ~crc;
}

static int wait_readable(int fd, unsigned int wait_ms)
{
    struct pollfd pfd;
    int ret;

    pfd.fd = fd;
    pfd.events = POLLIN;
    pfd.revents = 0;
    errno = 0;
    ret = poll(&pfd, 1, (int)wait_ms);
    if (ret <= 0)
        return -1;
    return 0;
}

static int print_message(const unsigned char *buffer, int length,
                         unsigned int expected_len)
{
    int i;

    printf("read len=%d crc32=%08x\n",
           length, crc32_ieee(buffer, (size_t)length));
    printf("first bytes:");
    for (i = 0; i < length && i < 16; i++)
        printf(" %02x", buffer[i]);
    printf("\n");

    if (expected_len && (unsigned int)length != expected_len)
    {
        printf("FAIL: length %d expected %u\n", length, expected_len);
        return -1;
    }
    return 0;
}

int main(int argc, char **argv)
{
    unsigned int node = 0;
    unsigned int session = 0;
    unsigned int expected_len = 0;
    unsigned int wait_ms = 10000;
    unsigned int window = 0;
    const char *mode = "full";
    int fd;
    int flags = O_RDWR;
    int ret;
    int length;
    struct ecl_can_addr addr;
    unsigned char buffer[16384];
    int nonblock = 0;
    int skip_poll = 0;

    if (argc > 1)
        node = (unsigned int)strtoul(argv[1], NULL, 0);
    if (argc > 2)
        session = (unsigned int)strtoul(argv[2], NULL, 0);
    if (argc > 3)
        expected_len = (unsigned int)strtoul(argv[3], NULL, 0);
    if (argc > 4)
        wait_ms = (unsigned int)strtoul(argv[4], NULL, 0);
    if (argc > 5)
        mode = argv[5];
    if (argc > 6)
        window = (unsigned int)strtoul(argv[6], NULL, 0);

    if (node >= ECL_CAN_MAX_NODES || session >= ECL_CAN_MAX_SESSIONS ||
        expected_len > 16384 || (window && (window < 1 || window > 8)))
    {
        fprintf(stderr, "invalid arguments\n");
        return 1;
    }

    if (!strcmp(mode, "nonblock"))
    {
        flags |= O_NONBLOCK;
        nonblock = 1;
    }
    else if (!strcmp(mode, "block"))
    {
        skip_poll = 1;
    }
    else if (strcmp(mode, "full") && strcmp(mode, "short"))
    {
        fprintf(stderr, "unknown mode: %s\n", mode);
        return 1;
    }

    if (!strcmp(mode, "short") && expected_len < 2)
    {
        fprintf(stderr, "short mode needs expected_len >= 2\n");
        return 1;
    }

    fd = open("/dev/ecl_can", flags);
    if (fd < 0)
    {
        perror("open /dev/ecl_can");
        return 1;
    }

    memset(&addr, 0, sizeof(addr));
    addr.node = (__u8)node;
    addr.session = (__u8)session;
    if (ioctl(fd, ECL_CAN_IOC_SET_CHANNEL, &addr) < 0)
    {
        perror("SET_CHANNEL");
        close(fd);
        return 1;
    }

    if (window)
    {
        if (ioctl(fd, ECL_CAN_IOC_SET_WINDOW, &window) < 0)
        {
            perror("SET_WINDOW");
            close(fd);
            return 1;
        }
    }

    if (nonblock)
    {
        errno = 0;
        ret = (int)read(fd, buffer, sizeof(buffer));
        if (ret != -1 || errno != EAGAIN)
        {
            printf("FAIL: empty nonblocking read ret=%d errno=%d\n", ret, errno);
            close(fd);
            return 1;
        }
        printf("nonblock empty read: EAGAIN ok\n");
    }

    if (!skip_poll && wait_readable(fd, wait_ms) < 0)
    {
        printf("FAIL: poll timeout or error\n");
        close(fd);
        return 1;
    }

    if (!strcmp(mode, "short"))
    {
        errno = 0;
        ret = (int)read(fd, buffer, expected_len - 1);
        if (ret != -1 || errno != EMSGSIZE)
        {
            printf("FAIL: short read ret=%d errno=%d\n", ret, errno);
            close(fd);
            return 1;
        }
        printf("short read: EMSGSIZE ok (message retained)\n");

        if (wait_readable(fd, wait_ms) < 0)
        {
            printf("FAIL: poll after short read\n");
            close(fd);
            return 1;
        }
    }

    errno = 0;
    length = (int)read(fd, buffer, sizeof(buffer));
    if (length < 0)
    {
        printf("FAIL: read ret=%d errno=%d\n", length, errno);
        close(fd);
        return 1;
    }

    if (print_message(buffer, length, expected_len) < 0)
    {
        close(fd);
        return 1;
    }

    printf("PASS: read length=%d mode=%s\n", length, mode);
    close(fd);
    return 0;
}
