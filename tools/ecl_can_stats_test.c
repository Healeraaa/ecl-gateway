/*
 * /dev/ecl_can receive statistics test for step 4.2.
 *
 * Usage:
 *   ecl_can_stats_test [node] [session] [wait_ms] [expected_rx_frames]
 *
 * The tool resets the channel statistics, waits, then prints the final
 * rx_frames/rx_messages/length_errors/dropped values.  Frames must be sent
 * from another process/terminal while the tool is waiting.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "ecl_can_uapi.h"

static void print_stats(const char *prefix, const struct ecl_can_stats *stats)
{
    printf("%s: rx_frames=%llu rx_messages=%llu length_errors=%llu "
           "seq_errors=%llu dropped=%llu bus_off_events=%llu\n",
           prefix,
           (unsigned long long)stats->rx_frames,
           (unsigned long long)stats->rx_messages,
           (unsigned long long)stats->length_errors,
           (unsigned long long)stats->seq_errors,
           (unsigned long long)stats->dropped,
           (unsigned long long)stats->bus_off_events);
}

int main(int argc, char **argv)
{
    unsigned int node = 0;
    unsigned int session = 0;
    unsigned int wait_ms = 3000;
    long expected = -1;
    int fd;
    struct ecl_can_addr addr;
    struct ecl_can_stats before;
    struct ecl_can_stats after;

    if (argc > 1)
        node = (unsigned int)strtoul(argv[1], NULL, 0);
    if (argc > 2)
        session = (unsigned int)strtoul(argv[2], NULL, 0);
    if (argc > 3)
        wait_ms = (unsigned int)strtoul(argv[3], NULL, 0);
    if (argc > 4)
        expected = strtol(argv[4], NULL, 0);

    if (node >= ECL_CAN_MAX_NODES || session >= ECL_CAN_MAX_SESSIONS)
    {
        fprintf(stderr, "invalid node/session\n");
        return 1;
    }

    fd = open("/dev/ecl_can", O_RDWR);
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

    if (ioctl(fd, ECL_CAN_IOC_RESET_STATS) < 0)
    {
        perror("RESET_STATS");
        close(fd);
        return 1;
    }

    if (ioctl(fd, ECL_CAN_IOC_GET_STATS, &before) < 0)
    {
        perror("GET_STATS(before)");
        close(fd);
        return 1;
    }

    printf("node=%u session=%u wait_ms=%u\n", node, session, wait_ms);
    print_stats("before", &before);

    usleep((useconds_t)wait_ms * 1000);

    if (ioctl(fd, ECL_CAN_IOC_GET_STATS, &after) < 0)
    {
        perror("GET_STATS(after)");
        close(fd);
        return 1;
    }
    print_stats("after", &after);

    if (expected >= 0)
    {
        if ((unsigned long long)after.rx_frames ==
            (unsigned long long)expected)
        {
            printf("PASS: rx_frames=%llu expected=%ld\n",
                   (unsigned long long)after.rx_frames, expected);
        }
        else
        {
            printf("FAIL: rx_frames=%llu expected=%ld\n",
                   (unsigned long long)after.rx_frames, expected);
            close(fd);
            return 1;
        }
    }

    close(fd);
    return 0;
}
