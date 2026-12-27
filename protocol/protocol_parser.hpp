#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

struct ProtocolFrame {
    std::uint8_t device_id{};
    std::uint32_t sample_frequency_hz{};
    std::uint32_t timestamp_ms{};
    std::vector<float> values;
};

struct ParserStats {
    std::uint64_t input_bytes{};
    std::uint64_t valid_frames{};
    std::uint64_t iv_frames{};
    std::uint64_t ecl_frames{};
    std::uint64_t crc_errors{};
    std::uint64_t length_errors{};
    std::uint64_t footer_errors{};
    std::uint64_t unknown_device_frames{};
    std::uint64_t discarded_bytes{};
};

class ProtocolParser {
public:
    using FrameHandler = std::function<void(const ProtocolFrame&)>;

    explicit ProtocolParser(FrameHandler handler = {});
    void feed(const std::uint8_t* data, std::size_t length);
    const ParserStats& stats() const { return stats_; }
    std::size_t bufferedBytes() const { return buffer_.size(); }

private:
    static constexpr std::size_t kMinFrameLength = 19;
    // 19 bytes of framing plus the MCU protocol maximum of 2048 float samples.
    static constexpr std::size_t kMaxFrameLength = 19 + 2048 * sizeof(float);

    void parseAvailable();
    void discardPrefix(std::size_t count);

    std::vector<std::uint8_t> buffer_;
    FrameHandler handler_;
    ParserStats stats_;
};
