#include "usb_service.hpp"

#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <glob.h>
#include <iomanip>
#include <iostream>
#include <limits>
#include <locale>
#include <poll.h>
#include <sstream>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#include <utility>

namespace {

const char* const kServiceVersion = "0.3.0";

std::string helloJson()
{
    return std::string("{\"type\":\"hello\",\"service\":\"ecl-usb-service\",\"version\":\"") +
           kServiceVersion + "\",\"protocol\":1}";
}

bool ensureDirectory(const std::string& directory, std::string& error)
{
    if (directory.empty() || directory == "/") {
        return true;
    }

    struct stat info {};
    if (::stat(directory.c_str(), &info) == 0) {
        if (!S_ISDIR(info.st_mode)) {
            error = "socket parent is not a directory: " + directory;
            return false;
        }
        return true;
    }
    if (errno != ENOENT) {
        error = "stat(" + directory + "): " + std::strerror(errno);
        return false;
    }
    const std::size_t slash = directory.find_last_of('/');
    if (slash != std::string::npos) {
        const std::string parent = slash == 0U ? "/" : directory.substr(0U, slash);
        if (!ensureDirectory(parent, error)) {
            return false;
        }
    }
    if (::mkdir(directory.c_str(), 0755) != 0 && errno != EEXIST) {
        error = "mkdir(" + directory + "): " + std::strerror(errno);
        return false;
    }
    if (::stat(directory.c_str(), &info) != 0 || !S_ISDIR(info.st_mode)) {
        error = "cannot create socket parent directory: " + directory;
        return false;
    }
    return true;
}

bool ensureParentDirectory(const std::string& socketPath, std::string& error)
{
    const std::size_t slash = socketPath.find_last_of('/');
    if (slash == std::string::npos || slash == 0U) {
        return true;
    }
    return ensureDirectory(socketPath.substr(0U, slash), error);
}

}  // namespace

UsbService::UsbService(UsbServiceOptions options)
    : options_(std::move(options))
{
    parser_ = makeParser();
}

UsbService::~UsbService()
{
    cleanup();
}

int64_t UsbService::nowMs() const
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

void UsbService::log(const std::string& message) const
{
    const std::time_t now = std::time(nullptr);
    char stamp[32] = {};
    std::strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", std::localtime(&now));
    std::cerr << "[" << stamp << "] ecl-usb-service: " << message << "\n" << std::flush;
}

std::unique_ptr<ProtocolParser> UsbService::makeParser()
{
    return std::make_unique<ProtocolParser>([this](const ProtocolFrame& frame) {
        onFrame(frame);
    });
}

void UsbService::addParserStats(ParserStats& destination, const ParserStats& source) const
{
    destination.input_bytes += source.input_bytes;
    destination.valid_frames += source.valid_frames;
    destination.iv_frames += source.iv_frames;
    destination.ecl_frames += source.ecl_frames;
    destination.crc_errors += source.crc_errors;
    destination.length_errors += source.length_errors;
    destination.footer_errors += source.footer_errors;
    destination.unknown_device_frames += source.unknown_device_frames;
    destination.discarded_bytes += source.discarded_bytes;
}

void UsbService::foldParserStats()
{
    if (!parser_) {
        return;
    }
    addParserStats(cumulative_, parser_->stats());
    // A partial frame left at disconnect is dropped when the parser is reset.
    if (parser_->bufferedBytes() > 0U) {
        cumulative_.discarded_bytes += parser_->bufferedBytes();
    }
}

ParserStats UsbService::currentParserStats() const
{
    ParserStats result = cumulative_;
    if (parser_) {
        addParserStats(result, parser_->stats());
    }
    return result;
}

bool UsbService::createSocket(std::string& error)
{
    sockaddr_un address{};
    if (options_.socket_path.size() >= sizeof(address.sun_path)) {
        error = "Unix socket path is too long: " + options_.socket_path;
        return false;
    }
    if (!ensureParentDirectory(options_.socket_path, error)) {
        return false;
    }
    if (::unlink(options_.socket_path.c_str()) != 0 && errno != ENOENT) {
        error = "unlink(" + options_.socket_path + "): " + std::strerror(errno);
        return false;
    }

    const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        error = "socket(AF_UNIX): " + std::string(std::strerror(errno));
        return false;
    }
    address.sun_family = AF_UNIX;
    std::strncpy(address.sun_path, options_.socket_path.c_str(), sizeof(address.sun_path) - 1U);
    if (::bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
        error = "bind(" + options_.socket_path + "): " + std::strerror(errno);
        ::close(fd);
        return false;
    }
    socket_created_ = true;
    if (::listen(fd, 16) != 0) {
        error = "listen(" + options_.socket_path + "): " + std::strerror(errno);
        ::close(fd);
        ::unlink(options_.socket_path.c_str());
        socket_created_ = false;
        return false;
    }
    ::chmod(options_.socket_path.c_str(), 0660);
    listen_fd_ = fd;
    return true;
}

void UsbService::cleanup()
{
    for (const Client& client : clients_) {
        if (client.fd >= 0) {
            ::close(client.fd);
        }
    }
    clients_.clear();
    device_.close();
    if (listen_fd_ >= 0) {
        ::close(listen_fd_);
        listen_fd_ = -1;
    }
    if (socket_created_) {
        ::unlink(options_.socket_path.c_str());
        socket_created_ = false;
    }
}

std::size_t UsbService::findClientByFd(int fd) const
{
    for (std::size_t i = 0; i < clients_.size(); ++i) {
        if (clients_[i].fd == fd) {
            return i;
        }
    }
    return clients_.size();
}

void UsbService::dropClient(std::size_t index)
{
    if (index >= clients_.size()) {
        return;
    }
    if (clients_[index].fd >= 0) {
        ::close(clients_[index].fd);
    }
    clients_.erase(clients_.begin() + static_cast<std::ptrdiff_t>(index));
}

void UsbService::flushClient(std::size_t index)
{
    if (index >= clients_.size()) {
        return;
    }
    Client& client = clients_[index];
    while (!client.out.empty()) {
        const ssize_t sent = ::send(client.fd, client.out.data(), client.out.size(),
                                    MSG_NOSIGNAL | MSG_DONTWAIT);
        if (sent > 0) {
            client.out.erase(0U, static_cast<std::size_t>(sent));
            continue;
        }
        if (sent < 0 && errno == EINTR) {
            continue;
        }
        if (sent < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            return;
        }
        dropClient(index);
        return;
    }
}

void UsbService::flushAllClients()
{
    for (std::size_t i = clients_.size(); i > 0U; --i) {
        flushClient(i - 1U);
    }
}

void UsbService::queueClientLine(std::size_t index, const std::string& line)
{
    if (index >= clients_.size()) {
        return;
    }
    clients_[index].out += line;
    clients_[index].out.push_back('\n');
}

void UsbService::queueBroadcast(const std::string& line)
{
    const std::string terminated = line + "\n";
    for (std::size_t i = clients_.size(); i > 0U; --i) {
        Client& client = clients_[i - 1U];
        if (client.out.size() + terminated.size() > kMaxClientBuffer) {
            log("client output buffer full; disconnecting slow client");
            dropClient(i - 1U);
            continue;
        }
        client.out += terminated;
    }
    flushAllClients();
}

void UsbService::acceptClients()
{
    for (;;) {
        const int fd = ::accept(listen_fd_, nullptr, nullptr);
        if (fd < 0) {
            if (errno == EINTR) {
                continue;
            }
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                return;
            }
            log("accept failed: " + std::string(std::strerror(errno)));
            return;
        }
        const int flags = ::fcntl(fd, F_GETFL, 0);
        if (flags < 0 || ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) != 0 ||
            ::fcntl(fd, F_SETFD, FD_CLOEXEC) != 0) {
            log("failed to configure client socket: " + std::string(std::strerror(errno)));
            ::close(fd);
            continue;
        }
        clients_.push_back(Client{fd, std::string()});
        enqueueHelloAndStats(clients_.size() - 1U);
    }
}

void UsbService::enqueueHelloAndStats(std::size_t index)
{
    queueClientLine(index, helloJson());
    queueClientLine(index, makeStatsJson(currentParserStats()));
    flushClient(index);
}

void UsbService::drainClient(std::size_t index)
{
    if (index >= clients_.size()) {
        return;
    }
    const int fd = clients_[index].fd;
    char buffer[512];
    for (;;) {
        const ssize_t received = ::read(fd, buffer, sizeof(buffer));
        if (received > 0) {
            continue;  // Commands are not currently defined; drain and ignore.
        }
        if (received == 0) {
            dropClient(index);
            return;
        }
        if (errno == EINTR) {
            continue;
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            return;
        }
        dropClient(index);
        return;
    }
}

bool UsbService::tryOpenDevice(int64_t now)
{
    std::string error;
    std::string actualDevice;
    if (!resolveDevicePath(actualDevice, error)) {
        ++open_failures_;
        if (open_failures_ == 1U || open_failures_ % 10U == 0U) {
            log("open device failed (" + std::to_string(open_failures_) + "): " + error);
        }
        next_open_ms_ = now + options_.reconnect_ms;
        return false;
    }
    if (device_.open(actualDevice, options_.baud, error)) {
        connected_ = true;
        if (ever_connected_) {
            ++reconnects_;
            log("reconnected to " + actualDevice);
        } else {
            ever_connected_ = true;
            log("opened " + actualDevice);
        }
        broadcastStats();
        return true;
    }
    ++open_failures_;
    if (open_failures_ == 1U || open_failures_ % 10U == 0U) {
        log("open device failed (" + std::to_string(open_failures_) + "): " + error);
    }
    next_open_ms_ = now + options_.reconnect_ms;
    return false;
}

bool UsbService::resolveDevicePath(std::string& actual, std::string& error) const
{
    if (options_.device.find_first_of("*?[") == std::string::npos) {
        actual = options_.device;
        return true;
    }

    glob_t matches {};
    const int result = ::glob(options_.device.c_str(), 0, nullptr, &matches);
    if (result == GLOB_NOMATCH || matches.gl_pathc == 0U) {
        ::globfree(&matches);
        error = "no device matches " + options_.device;
        return false;
    }
    if (result != 0) {
        ::globfree(&matches);
        error = "glob(" + options_.device + ") failed";
        return false;
    }
    actual = matches.gl_pathv[0];
    ::globfree(&matches);
    return true;
}

void UsbService::handleDeviceDisconnect(const std::string& reason, int64_t now)
{
    if (!connected_ && !device_.isOpen()) {
        return;
    }
    device_.close();
    foldParserStats();
    parser_ = makeParser();
    if (connected_) {
        ++disconnects_;
    }
    connected_ = false;
    next_open_ms_ = now + options_.reconnect_ms;
    log("device disconnected: " + reason + "; retrying in " +
        std::to_string(options_.reconnect_ms) + " ms");
    broadcastStats();
}

void UsbService::readDevice(int64_t now)
{
    if (!device_.isOpen()) {
        return;
    }
    std::uint8_t buffer[4096];
    for (;;) {
        const ssize_t received = ::read(device_.fd(), buffer, sizeof(buffer));
        if (received > 0) {
            parser_->feed(buffer, static_cast<std::size_t>(received));
            continue;
        }
        if (received == 0) {
            pollfd hangup{};
            hangup.fd = device_.fd();
            const int result = ::poll(&hangup, 1, 0);
            if (result > 0 && (hangup.revents & (POLLHUP | POLLERR | POLLNVAL)) != 0) {
                handleDeviceDisconnect("device hangup", now);
            }
            return;
        }
        if (errno == EINTR) {
            continue;
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            return;
        }
        handleDeviceDisconnect("read: " + std::string(std::strerror(errno)), now);
        return;
    }
}

void UsbService::onFrame(const ProtocolFrame& frame)
{
    queueBroadcast(makeFrameJson(frame));
}

std::string UsbService::jsonEscape(const std::string& value) const
{
    std::string escaped;
    escaped.reserve(value.size() + 8U);
    for (const unsigned char ch : value) {
        switch (ch) {
        case '"': escaped += "\\\""; break;
        case '\\': escaped += "\\\\"; break;
        case '\b': escaped += "\\b"; break;
        case '\f': escaped += "\\f"; break;
        case '\n': escaped += "\\n"; break;
        case '\r': escaped += "\\r"; break;
        case '\t': escaped += "\\t"; break;
        default:
            if (ch < 0x20U) {
                char buffer[8];
                std::snprintf(buffer, sizeof(buffer), "\\u%04x", static_cast<unsigned>(ch));
                escaped += buffer;
            } else {
                escaped.push_back(static_cast<char>(ch));
            }
            break;
        }
    }
    return escaped;
}

std::string UsbService::makeFrameJson(const ProtocolFrame& frame) const
{
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << "{\"type\":\"ecl_frame\",\"device_id\":"
        << static_cast<unsigned>(frame.device_id)
        << ",\"sample_frequency_hz\":" << frame.sample_frequency_hz
        << ",\"timestamp_ms\":" << frame.timestamp_ms
        << ",\"values\":[";
    out << std::setprecision(std::numeric_limits<float>::max_digits10);
    for (std::size_t i = 0; i < frame.values.size(); ++i) {
        if (i != 0U) {
            out << ',';
        }
        const float value = frame.values[i];
        if (std::isfinite(value)) {
            out << value;
        } else {
            out << "null";
        }
    }
    out << "]}";
    return out.str();
}

std::string UsbService::makeStatsJson(const ParserStats& stats) const
{
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << "{\"type\":\"stats\",\"service\":\"ecl-usb-service\",\"version\":\""
        << kServiceVersion << "\",\"device\":\"" << jsonEscape(options_.device)
        << "\",\"socket\":\"" << jsonEscape(options_.socket_path)
        << "\",\"connected\":" << (connected_ ? "true" : "false")
        << ",\"clients\":" << clients_.size()
        << ",\"input_bytes\":" << stats.input_bytes
        << ",\"valid_frames\":" << stats.valid_frames
        << ",\"iv_frames\":" << stats.iv_frames
        << ",\"ecl_frames\":" << stats.ecl_frames
        << ",\"unknown_device_frames\":" << stats.unknown_device_frames
        << ",\"discarded_bytes\":" << stats.discarded_bytes
        << ",\"crc_errors\":" << stats.crc_errors
        << ",\"length_errors\":" << stats.length_errors
        << ",\"footer_errors\":" << stats.footer_errors
        << ",\"disconnects\":" << disconnects_
        << ",\"reconnects\":" << reconnects_
        << ",\"open_failures\":" << open_failures_
        << ",\"pid\":" << static_cast<long long>(::getpid())
        << "}";
    return out.str();
}

void UsbService::broadcastStats()
{
    queueBroadcast(makeStatsJson(currentParserStats()));
}

void UsbService::logStats(int64_t now)
{
    if (now < next_log_ms_) {
        return;
    }
    const ParserStats stats = currentParserStats();
    log("stats input_bytes=" + std::to_string(stats.input_bytes) +
        " valid_frames=" + std::to_string(stats.valid_frames) +
        " iv_frames=" + std::to_string(stats.iv_frames) +
        " ecl_frames=" + std::to_string(stats.ecl_frames) +
        " crc_errors=" + std::to_string(stats.crc_errors) +
        " length_errors=" + std::to_string(stats.length_errors) +
        " footer_errors=" + std::to_string(stats.footer_errors) +
        " disconnects=" + std::to_string(disconnects_) +
        " connected=" + (connected_ ? "true" : "false") +
        " clients=" + std::to_string(clients_.size()));
    next_log_ms_ = now + 10000;
}

int UsbService::run()
{
    std::string error;
    if (!createSocket(error)) {
        log("failed to create socket: " + error);
        return 1;
    }
    log("listening on " + options_.socket_path + " for " + options_.device +
        " at " + std::to_string(options_.baud) + " baud");

    int64_t now = nowMs();
    next_open_ms_ = now;
    next_stats_ms_ = options_.stats_interval_ms > 0
                         ? now + options_.stats_interval_ms
                         : std::numeric_limits<int64_t>::max();
    next_log_ms_ = now + 10000;

    while (!g_usb_stop) {
        now = nowMs();
        if (!device_.isOpen() && now >= next_open_ms_) {
            tryOpenDevice(now);
        }
        if (options_.stats_interval_ms > 0 && now >= next_stats_ms_) {
            broadcastStats();
            next_stats_ms_ = now + options_.stats_interval_ms;
        }
        logStats(now);

        int timeout = 100;
        if (!device_.isOpen()) {
            const int64_t wait = next_open_ms_ - now;
            if (wait < timeout) {
                timeout = wait < 0 ? 0 : static_cast<int>(wait);
            }
        }
        if (options_.stats_interval_ms > 0) {
            const int64_t wait = next_stats_ms_ - now;
            if (wait < timeout) {
                timeout = wait < 0 ? 0 : static_cast<int>(wait);
            }
        }

        std::vector<pollfd> fds;
        fds.push_back(pollfd{listen_fd_, POLLIN, 0});
        int devicePollIndex = -1;
        if (device_.isOpen()) {
            devicePollIndex = static_cast<int>(fds.size());
            fds.push_back(pollfd{device_.fd(), POLLIN, 0});
        }
        const int clientBase = static_cast<int>(fds.size());
        std::vector<int> polledClientFds;
        polledClientFds.reserve(clients_.size());
        for (const Client& client : clients_) {
            short events = POLLIN;
            if (!client.out.empty()) {
                events |= POLLOUT;
            }
            fds.push_back(pollfd{client.fd, events, 0});
            polledClientFds.push_back(client.fd);
        }

        const int ready = ::poll(fds.data(), fds.size(), timeout);
        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }
            log("poll failed: " + std::string(std::strerror(errno)));
            continue;
        }
        if (ready == 0) {
            continue;
        }

        if ((fds[0].revents & POLLIN) != 0) {
            acceptClients();
        }
        if (devicePollIndex >= 0) {
            const short revents = fds[static_cast<std::size_t>(devicePollIndex)].revents;
            if ((revents & POLLIN) != 0) {
                readDevice(now);
            }
            if (connected_ && (revents & (POLLHUP | POLLERR | POLLNVAL)) != 0) {
                handleDeviceDisconnect("device poll hangup", now);
            }
        }
        for (std::size_t i = 0; i < polledClientFds.size(); ++i) {
            const short revents = fds[static_cast<std::size_t>(clientBase) + i].revents;
            if (revents == 0) {
                continue;
            }
            const int fd = polledClientFds[i];
            std::size_t index = findClientByFd(fd);
            if (index == clients_.size()) {
                continue;
            }
            if ((revents & POLLIN) != 0) {
                drainClient(index);
                index = findClientByFd(fd);
                if (index == clients_.size()) {
                    continue;
                }
            }
            if ((revents & (POLLHUP | POLLERR | POLLNVAL)) != 0) {
                dropClient(index);
                continue;
            }
            if ((revents & POLLOUT) != 0) {
                flushClient(index);
            }
        }
    }

    const ParserStats finalStats = currentParserStats();
    log("stopping: valid_frames=" + std::to_string(finalStats.valid_frames) +
        " crc_errors=" + std::to_string(finalStats.crc_errors) +
        " length_errors=" + std::to_string(finalStats.length_errors) +
        " footer_errors=" + std::to_string(finalStats.footer_errors) +
        " disconnects=" + std::to_string(disconnects_));
    cleanup();
    return 0;
}
