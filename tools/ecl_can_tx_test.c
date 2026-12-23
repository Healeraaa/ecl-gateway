/*
 * Host-to-node write test for /dev/ecl_can.
 *
 * Usage:
 *   ecl_can_tx_test [node] [session] [length] [timeout_ms]
 *
 * The payload is deterministic: byte i = i & 0xFF.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/time.h>
#include <unistd.h>

#include "ecl_can_uapi.h"

static long elapsed_ms(const struct timeval *start, const struct timeval *end)
{
    long sec = (long)(end->tv_sec - start->tv_sec);
    long usec = (long)(end->tv_usec - start->tv_usec);

    return sec * 1000 + usec / 1000;
}

static void print_stats(const struct ecl_can_stats *stats)
{
    printf("tx_messages=%llu tx_frames=%llu rx_frames=%llu "
           "retries=%llu cts_timeouts=%llu ack_timeouts=%llu "
           "nacks=%llu can_tx_errors=%llu\n",
           (unsigned long long)stats->tx_messages,
           (unsigned long long)stats->tx_frames,
           (unsigned long long)stats->rx_frames,
           (unsigned long long)stats->retries,
           (unsigned long long)stats->cts_timeouts,
           (unsigned long long)stats->ack_timeouts,
           (unsigned long long)stats->nacks,
           (unsigned long long)stats->can_tx_errors);
}

int main(int argc, char **argv)
{
    unsigned int node = 0;
    unsigned int session = 0;
    unsigned int length = 10;
    unsigned int timeout_ms = 0;
    unsigned int i;
    int fd;
    int ret;
    int saved_errno;
    struct ecl_can_addr addr;
    struct ecl_can_stats before;
    struct ecl_can_stats after;
    struct timeval start;
    struct timeval end;
    unsigned char *payload;

    if (argc > 1)
        node = (unsigned int)strtoul(argv[1], NULL, 0);
    if (argc > 2)
        session = (unsigned int)strtoul(argv[2], NULL, 0);
    if (argc > 3)
        length = (unsigned int)strtoul(argv[3], NULL, 0);
    if (argc > 4)
        timeout_ms = (unsigned int)strtoul(argv[4], NULL, 0);

    if (node >= ECL_CAN_MAX_NODES || session >= ECL_CAN_MAX_SESSIONS ||
        length < 1 || length > 16384)
    {
        fprintf(stderr, "invalid arguments\n");
        return 1;
    }

    payload = malloc(length);
    if (!payload)
    {
        perror("malloc");
        return 1;
    }
    for (i = 0; i < length; i++)
        payload[i] = (unsigned char)(i & 0xFF);

    fd = open("/dev/ecl_can", O_RDWR);
    if (fd < 0)
    {
        perror("open /dev/ecl_can");
        free(payload);
        return 1;
    }

    memset(&addr, 0, sizeof(addr));
    addr.node = (__u8)node;
    addr.session = (__u8)session;
    if (ioctl(fd, ECL_CAN_IOC_SET_CHANNEL, &addr) < 0)
    {
        perror("SET_CHANNEL");
        close(fd);
        free(payload);
        return 1;
    }

    if (timeout_ms)
    {
        if (ioctl(fd, ECL_CAN_IOC_SET_TIMEOUT, &timeout_ms) < 0)
        {
            perror("SET_TIMEOUT");
            close(fd);
            free(payload);
            return 1;
        }
    }

    if (ioctl(fd, ECL_CAN_IOC_GET_STATS, &before) < 0)
    {
        perror("GET_STATS(before)");
        close(fd);
        free(payload);
        return 1;
    }
    printf("node=%u session=%u length=%u timeout_ms=%u\n",
           node, session, length, timeout_ms);
    print_stats(&before);

    gettimeofday(&start, NULL);
    errno = 0;
    ret = (int)write(fd, payload, length);
    saved_errno = errno;
    gettimeofday(&end, NULL);

    if (ret == (int)length)
        printf("PASS: write returned %d bytes in %ld ms\n",
               ret, elapsed_ms(&start, &end));
    else
        printf("FAIL: write returned %d errno=%d in %ld ms\n",
               ret, saved_errno, elapsed_ms(&start, &end));

    if (ioctl(fd, ECL_CAN_IOC_GET_STATS, &after) < 0)
        perror("GET_STATS(after)");
    else
        print_stats(&after);

    close(fd);
    free(payload);
    return ret == (int)length ? 0 : 1;
}
