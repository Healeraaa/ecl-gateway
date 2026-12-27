#include "serial_device.hpp"
#include "usb_service.hpp"

#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>

volatile std::sig_atomic_t g_usb_stop = 0;

namespace {

void handleSignal(int)
{
    g_usb_stop = 1;
}

void printUsage(std::ostream& out)
{
    out << "Usage: ecl-usb-service [options]\n"
           "\n"
           "Read EC-ECL frames from a USB CDC serial device, validate them with\n"
           "the original EC-ECL ProtocolParser, and publish JSON Lines on a Unix\n"
           "domain socket.\n"
           "\n"
           "Options:\n"
           "  --device PATH             serial device (default: /dev/ttyACM0)\n"
           "  --socket PATH             Unix socket (default: /run/ecl-gateway/usb.sock)\n"
           "  --baud N                  baud rate (default: 115200)\n"
           "  --reconnect-ms N          disconnect retry interval (default: 1000)\n"
           "  --stats-interval-ms N     periodic stats interval, 0 disables (default: 1000)\n"
           "  --help                    show this help\n"
           "  --version                 show version\n";
}

bool parseInteger(const char* text, int& value)
{
    errno = 0;
    char* end = nullptr;
    const long parsed = std::strtol(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0' || parsed < -2147483647L || parsed > 2147483647L) {
        return false;
    }
    value = static_cast<int>(parsed);
    return true;
}

bool parseArguments(int argc, char** argv, UsbServiceOptions& options, std::string& error)
{
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            printUsage(std::cout);
            std::exit(0);
        }
        if (arg == "--version") {
            std::cout << "ecl-usb-service 0.3.0\n";
            std::exit(0);
        }

        std::string option = arg;
        std::string value;
        const std::size_t equals = arg.find('=');
        if (equals != std::string::npos) {
            option = arg.substr(0U, equals);
            value = arg.substr(equals + 1U);
        }
        const bool isValueOption = option == "--device" || option == "--socket" ||
                                   option == "--baud" || option == "--reconnect-ms" ||
                                   option == "--stats-interval-ms";
        if (!isValueOption) {
            error = "unknown option: " + arg;
            return false;
        }
        if (equals == std::string::npos) {
            if (i + 1 >= argc) {
                error = "missing value for " + option;
                return false;
            }
            value = argv[++i];
        }

        if (option == "--device") {
            options.device = value;
        } else if (option == "--socket") {
            options.socket_path = value;
        } else {
            int parsed = 0;
            if (!parseInteger(value.c_str(), parsed)) {
                error = "invalid integer for " + option + ": " + value;
                return false;
            }
            if (option == "--baud") {
                options.baud = parsed;
            } else if (option == "--reconnect-ms") {
                options.reconnect_ms = parsed;
            } else {
                options.stats_interval_ms = parsed;
            }
        }
    }

    if (options.device.empty()) {
        error = "device path must not be empty";
        return false;
    }
    if (options.socket_path.empty()) {
        error = "socket path must not be empty";
        return false;
    }
    if (!baudRateSupported(options.baud)) {
        error = "unsupported baud rate: " + std::to_string(options.baud);
        return false;
    }
    if (options.reconnect_ms <= 0) {
        error = "reconnect-ms must be positive";
        return false;
    }
    if (options.stats_interval_ms < 0) {
        error = "stats-interval-ms must be >= 0";
        return false;
    }
    return true;
}

}  // namespace

int main(int argc, char** argv)
{
    UsbServiceOptions options;
    std::string error;
    if (!parseArguments(argc, argv, options, error)) {
        std::cerr << "ecl-usb-service: " << error << "\n\n";
        printUsage(std::cerr);
        return 2;
    }

    struct sigaction action {};
    action.sa_handler = handleSignal;
    sigemptyset(&action.sa_mask);
    sigaction(SIGINT, &action, nullptr);
    sigaction(SIGTERM, &action, nullptr);
    std::signal(SIGPIPE, SIG_IGN);

    UsbService service(options);
    return service.run();
}
