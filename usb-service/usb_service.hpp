#pragma once

#include "protocol_parser.hpp"
#include "serial_device.hpp"

#include <csignal>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

extern volatile std::sig_atomic_t g_usb_stop;

struct UsbServiceOptions {
    std::string device = "/dev/ttyACM0";
    std::string socket_path = "/run/ecl-gateway/usb.sock";
    int baud = 115200;
    int reconnect_ms = 1000;
    int stats_interval_ms = 1000;
};

class UsbService {
public:
    explicit UsbService(UsbServiceOptions options);
    ~UsbService();

    UsbService(const UsbService&) = delete;
    UsbService& operator=(const UsbService&) = delete;

    int run();

private:
    struct Client {
        int fd = -1;
        std::string out;
    };

    static constexpr std::size_t kMaxClientBuffer = 4U * 1024U * 1024U;

    void cleanup();
    bool createSocket(std::string& error);
    void acceptClients();
    void drainClient(size_t index);
    void dropClient(size_t index);
    void flushClient(size_t index);
    void flushAllClients();

    void queueBroadcast(const std::string& line);
    void queueClientLine(size_t index, const std::string& line);
    void enqueueHelloAndStats(size_t index);

    int64_t nowMs() const;
    void log(const std::string& message) const;

    std::unique_ptr<ProtocolParser> makeParser();
    void foldParserStats();
    void addParserStats(ParserStats& destination, const ParserStats& source) const;
    ParserStats currentParserStats() const;

    bool tryOpenDevice(int64_t now);
    bool resolveDevicePath(std::string& actual, std::string& error) const;
    void handleDeviceDisconnect(const std::string& reason, int64_t now);
    void readDevice(int64_t now);

    void onFrame(const ProtocolFrame& frame);
    std::string makeFrameJson(const ProtocolFrame& frame) const;
    std::string makeStatsJson(const ParserStats& stats) const;
    void broadcastStats();
    void logStats(int64_t now);

    std::size_t findClientByFd(int fd) const;
    std::string jsonEscape(const std::string& value) const;

    UsbServiceOptions options_;
    int listen_fd_ = -1;
    bool socket_created_ = false;
    SerialDevice device_;
    std::unique_ptr<ProtocolParser> parser_;
    std::vector<Client> clients_;
    ParserStats cumulative_{};
    bool connected_ = false;
    bool ever_connected_ = false;
    std::uint64_t disconnects_ = 0;
    std::uint64_t reconnects_ = 0;
    std::uint64_t open_failures_ = 0;
    int64_t next_open_ms_ = 0;
    int64_t next_stats_ms_ = 0;
    int64_t next_log_ms_ = 0;
};
