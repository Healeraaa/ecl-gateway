#pragma once

#include <string>

bool baudRateSupported(int baud);

class SerialDevice {
public:
    SerialDevice() = default;
    ~SerialDevice();

    SerialDevice(const SerialDevice&) = delete;
    SerialDevice& operator=(const SerialDevice&) = delete;

    bool open(const std::string& path, int baud, std::string& error);
    void close();
    int fd() const { return fd_; }
    bool isOpen() const { return fd_ >= 0; }

private:
    int fd_ = -1;
};
