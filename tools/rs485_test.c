/*
 * rs485_test.c - minimal RK3568 RS485 bring-up test tool
 *
 * Hardware/driver verified on this board:
 *   /dev/rs485_ctl : topeet manual direction switch
 *                    ioctl(fd, 0, 0) -> receiver
 *                    ioctl(fd, 0, 1) -> sender
 *                    ioctl(fd, 1, &state) -> read state
 *   /dev/ttyS7     : UART7 connected to SIT3485E
 *
 * This is a test utility, not the final gateway application.
 * It intentionally does not use Qt, Modbus, or the EC-ECL protocol.
 *
 * Build (Buildroot cross compiler):
 *   aarch64-buildroot-linux-gnu-gcc -O2 -Wall -Wextra -D_GNU_SOURCE \
 *       -o rs485_test rs485_test.c
 *
 * Run on board (root):
 *   /mnt/nfs/ecl-gateway/rs485_test state
 *   /mnt/nfs/ecl-gateway/rs485_test dir 0
 *   /mnt/nfs/ecl-gateway/rs485_test rx 5000
 *   /mnt/nfs/ecl-gateway/rs485_test tx "hello-rs485"
 */

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#define RS485_CTL_DEV "/dev/rs485_ctl"
#define RS485_TTY_DEV "/dev/ttyS7"

/* ioctl commands defined in drivers/misc/485_ctrl/rs485_ctl.c */
#define CMD_SWITCH_STATE 0
#define CMD_GET_STATE 1

static const char *g_ctl_dev = RS485_CTL_DEV;
static const char *g_tty_dev = RS485_TTY_DEV;

static int open_ctl(void)
{
    int fd = open(g_ctl_dev, O_RDWR);

    if (fd < 0) {
        fprintf(stderr, "open %s failed: %s\n", g_ctl_dev, strerror(errno));
    }
    return fd;
}

static int open_tty(void)
{
    int fd = open(g_tty_dev, O_RDWR | O_NOCTTY);

    if (fd < 0) {
        fprintf(stderr, "open %s failed: %s\n", g_tty_dev, strerror(errno));
    }
    return fd;
}

static int set_direction(int ctl_fd, int tx)
{
    if (ioctl(ctl_fd, CMD_SWITCH_STATE, (unsigned long)tx) < 0) {
        fprintf(stderr, "ioctl switch state=%d failed: %s\n", tx, strerror(errno));
        return -1;
    }
    return 0;
}

static int get_direction(int ctl_fd, int *state)
{
    if (ioctl(ctl_fd, CMD_GET_STATE, state) < 0) {
        fprintf(stderr, "ioctl get state failed: %s\n", strerror(errno));
        return -1;
    }
    return 0;
}

static int configure_tty(int fd)
{
    struct termios tio;

    if (tcgetattr(fd, &tio) < 0) {
        fprintf(stderr, "tcgetattr failed: %s\n", strerror(errno));
        return -1;
    }

    cfmakeraw(&tio);
    tio.c_cflag |= (CLOCAL | CREAD);
    tio.c_cflag &= ~(PARENB | CSTOPB | CSIZE);
    tio.c_cflag |= CS8;
    cfsetispeed(&tio, B115200);
    cfsetospeed(&tio, B115200);
    tio.c_cc[VMIN] = 0;
    tio.c_cc[VTIME] = 0;

    if (tcsetattr(fd, TCSANOW, &tio) < 0) {
        fprintf(stderr, "tcsetattr failed: %s\n", strerror(errno));
        return -1;
    }

    tcflush(fd, TCIOFLUSH);
    return 0;
}

static void print_payload(const unsigned char *buf, ssize_t len)
{
    ssize_t i;

    printf("RX %zd bytes:", len);
    for (i = 0; i < len; ++i) {
        printf(" %02X", buf[i]);
    }
    printf("\nRX ASCII: \"");
    for (i = 0; i < len; ++i) {
        unsigned char c = buf[i];
        putchar((c >= 0x20 && c <= 0x7E) ? c : '.');
    }
    printf("\"\n");
    fflush(stdout);
}

static long long monotonic_ms(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL;
}

static int cmd_state(void)
{
    int ctl_fd = open_ctl();
    int state = -1;

    if (ctl_fd < 0) {
        return 1;
    }
    if (get_direction(ctl_fd, &state) < 0) {
        close(ctl_fd);
        return 1;
    }
    printf("rs485 direction = %d (%s)\n", state, state ? "TX" : "RX");
    close(ctl_fd);
    return 0;
}

static int cmd_dir(int tx)
{
    int ctl_fd = open_ctl();
    int state = -1;

    if (ctl_fd < 0) {
        return 1;
    }
    if (set_direction(ctl_fd, tx) < 0) {
        close(ctl_fd);
        return 1;
    }
    if (get_direction(ctl_fd, &state) < 0) {
        close(ctl_fd);
        return 1;
    }
    printf("rs485 direction set to %d (%s)\n", state, state ? "TX" : "RX");
    close(ctl_fd);
    return 0;
}

static int cmd_rx(int timeout_ms)
{
    int ctl_fd = open_ctl();
    int tty_fd = -1;
    long long deadline;
    int ret = 1;

    if (ctl_fd < 0) {
        return 1;
    }
    if (set_direction(ctl_fd, 0) < 0) {
        close(ctl_fd);
        return 1;
    }
    tty_fd = open_tty();
    if (tty_fd < 0) {
        close(ctl_fd);
        return 1;
    }
    if (configure_tty(tty_fd) < 0) {
        close(tty_fd);
        close(ctl_fd);
        return 1;
    }

    printf("RX mode, waiting %d ms on %s (USB-RS485 -> board A/B)\n",
           timeout_ms, g_tty_dev);
    fflush(stdout);

    deadline = monotonic_ms() + timeout_ms;
    while (monotonic_ms() < deadline) {
        struct pollfd pfd;
        int remaining = (int)(deadline - monotonic_ms());
        int pr;
        unsigned char buf[512];
        ssize_t n;

        if (remaining <= 0) {
            break;
        }
        pfd.fd = tty_fd;
        pfd.events = POLLIN;
        pfd.revents = 0;
        pr = poll(&pfd, 1, remaining);
        if (pr < 0) {
            if (errno == EINTR) {
                continue;
            }
            fprintf(stderr, "poll failed: %s\n", strerror(errno));
            break;
        }
        if (pr == 0) {
            break;
        }
        if ((pfd.revents & POLLIN) == 0) {
            continue;
        }
        n = read(tty_fd, buf, sizeof(buf));
        if (n > 0) {
            print_payload(buf, n);
            ret = 0;
            break;
        }
        if (n < 0 && errno != EINTR) {
            fprintf(stderr, "read failed: %s\n", strerror(errno));
            break;
        }
    }

    if (ret != 0) {
        printf("RX timeout / no data\n");
    }
    set_direction(ctl_fd, 0);
    close(tty_fd);
    close(ctl_fd);
    return ret;
}

static int write_all(int fd, const unsigned char *buf, size_t len)
{
    size_t off = 0;

    while (off < len) {
        ssize_t n = write(fd, buf + off, len - off);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        off += (size_t)n;
    }
    return 0;
}

static int cmd_tx(const char *message)
{
    int ctl_fd = open_ctl();
    int tty_fd = -1;
    int ret = 1;
    size_t len;

    if (ctl_fd < 0) {
        return 1;
    }
    tty_fd = open_tty();
    if (tty_fd < 0) {
        close(ctl_fd);
        return 1;
    }
    if (configure_tty(tty_fd) < 0) {
        close(tty_fd);
        close(ctl_fd);
        return 1;
    }

    len = strlen(message);
    printf("TX %zu bytes: %s\n", len, message);
    fflush(stdout);

    if (set_direction(ctl_fd, 1) < 0) {
        goto out;
    }
    if (write_all(tty_fd, (const unsigned char *)message, len) < 0) {
        fprintf(stderr, "write failed: %s\n", strerror(errno));
        goto out;
    }
    if (tcdrain(tty_fd) < 0) {
        fprintf(stderr, "tcdrain failed: %s\n", strerror(errno));
        goto out;
    }
    printf("TX drained\n");
    ret = 0;

out:
    set_direction(ctl_fd, 0);
    close(tty_fd);
    close(ctl_fd);
    return ret;
}

static void usage(const char *prog)
{
    fprintf(stderr,
            "usage:\n"
            "  %s state\n"
            "  %s dir 0|1\n"
            "  %s rx [timeout_ms]\n"
            "  %s tx [message]\n",
            prog, prog, prog, prog);
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        usage(argv[0]);
        return 2;
    }

    if (strcmp(argv[1], "state") == 0) {
        return cmd_state();
    }
    if (strcmp(argv[1], "dir") == 0) {
        if (argc != 3 || (strcmp(argv[2], "0") != 0 && strcmp(argv[2], "1") != 0)) {
            usage(argv[0]);
            return 2;
        }
        return cmd_dir(atoi(argv[2]));
    }
    if (strcmp(argv[1], "rx") == 0) {
        int timeout_ms = 5000;

        if (argc >= 3) {
            timeout_ms = atoi(argv[2]);
            if (timeout_ms <= 0) {
                fprintf(stderr, "timeout_ms must be positive\n");
                return 2;
            }
        }
        return cmd_rx(timeout_ms);
    }
    if (strcmp(argv[1], "tx") == 0) {
        const char *message = "hello-rs485";

        if (argc >= 3) {
            message = argv[2];
        }
        return cmd_tx(message);
    }

    usage(argv[0]);
    return 2;
}
