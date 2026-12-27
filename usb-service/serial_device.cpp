#include "serial_device.hpp"

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <termios.h>
#include <unistd.h>

namespace {

speed_t baudToSpeed(int baud)
{
    switch (baud) {
    case 9600: return B9600;
    case 19200: return B19200;
    case 38400: return B38400;
    case 57600: return B57600;
    case 115200: return B115200;
    case 230400: return B230400;
#ifdef B460800
    case 460800: return B460800;
#endif
#ifdef B921600
    case 921600: return B921600;
#endif
    default: return 0;
    }
}

}  // namespace

bool baudRateSupported(int baud)
{
    return baudToSpeed(baud) != 0;
}

SerialDevice::~SerialDevice()
{
    close();
}

bool SerialDevice::open(const std::string& path, int baud, std::string& error)
{
    close();
    const speed_t speed = baudToSpeed(baud);
    if (speed == 0) {
        error = "unsupported baud rate: " + std::to_string(baud);
        return false;
    }

    fd_ = ::open(path.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    if (fd_ < 0) {
        error = "open(" + path + "): " + std::strerror(errno);
        return false;
    }

    termios tty{};
    if (::tcgetattr(fd_, &tty) != 0) {
        error = "tcgetattr(" + path + "): " + std::strerror(errno);
        close();
        return false;
    }

    ::cfmakeraw(&tty);
    tty.c_cflag |= static_cast<tcflag_t>(CLOCAL | CREAD);
    tty.c_cflag &= static_cast<tcflag_t>(~CRTSCTS);
    tty.c_cc[VMIN] = 0;
    tty.c_cc[VTIME] = 0;
    ::cfsetispeed(&tty, speed);
    ::cfsetospeed(&tty, speed);

    if (::tcsetattr(fd_, TCSANOW, &tty) != 0) {
        error = "tcsetattr(" + path + "): " + std::strerror(errno);
        close();
        return false;
    }
    ::tcflush(fd_, TCIFLUSH);
    return true;
}

void SerialDevice::close()
{
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
}
