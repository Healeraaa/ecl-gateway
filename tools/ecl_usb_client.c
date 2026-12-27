#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

static long long nowMs(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL;
}

int main(int argc, char **argv)
{
    const char *path = argc > 1 ? argv[1] : "/run/ecl-gateway/usb.sock";
    int maxLines = argc > 2 ? atoi(argv[2]) : 0;
    int timeoutMs = argc > 3 ? atoi(argv[3]) : 5000;

    if (maxLines < 0 || timeoutMs < 0) {
        fprintf(stderr, "usage: %s [socket] [max-lines] [timeout-ms]\n", argv[0]);
        return 2;
    }

    struct sockaddr_un address;
    memset(&address, 0, sizeof(address));
    address.sun_family = AF_UNIX;
    if (strlen(path) >= sizeof(address.sun_path)) {
        fprintf(stderr, "socket path too long: %s\n", path);
        return 2;
    }
    strcpy(address.sun_path, path);

    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
        perror("socket");
        return 1;
    }
    if (connect(fd, (struct sockaddr *)&address, sizeof(address)) != 0) {
        fprintf(stderr, "connect(%s): %s\n", path, strerror(errno));
        close(fd);
        return 1;
    }

    const long long deadline = nowMs() + timeoutMs;
    int lines = 0;
    char buffer[65536];
    int result = 0;
    for (;;) {
        int remaining = (int)(deadline - nowMs());
        if (remaining < 0)
            remaining = 0;
        struct pollfd pfd;
        pfd.fd = fd;
        pfd.events = POLLIN;
        pfd.revents = 0;
        int ready = poll(&pfd, 1, remaining);
        if (ready < 0) {
            if (errno == EINTR)
                continue;
            perror("poll");
            result = 1;
            break;
        }
        if (ready == 0) {
            fprintf(stderr, "timeout after %d ms\n", timeoutMs);
            result = 2;
            break;
        }
        ssize_t received = read(fd, buffer, sizeof(buffer));
        if (received < 0) {
            if (errno == EINTR)
                continue;
            perror("read");
            result = 1;
            break;
        }
        if (received == 0)
            break;
        if (fwrite(buffer, 1, (size_t)received, stdout) != (size_t)received) {
            perror("fwrite");
            result = 1;
            break;
        }
        fflush(stdout);
        for (ssize_t i = 0; i < received; ++i) {
            if (buffer[i] == '\n')
                ++lines;
        }
        if (maxLines > 0 && lines >= maxLines)
            break;
    }
    close(fd);
    return result;
}
