#include "protocol_parser.hpp"

#include "crc16.hpp"

#include <algorithm>
#include <cstring>

namespace {

std::uint16_t readLe16(const std::uint8_t* p)
{
    return static_cast<std::uint16_t>(p[0]) |
           (static_cast<std::uint16_t>(p[1]) << 8U);
}

std::uint32_t readLe32(const std::uint8_t* p)
{
    return static_cast<std::uint32_t>(p[0]) |
           (static_cast<std::uint32_t>(p[1]) << 8U) |
           (static_cast<std::uint32_t>(p[2]) << 16U) |
           (static_cast<std::uint32_t>(p[3]) << 24U);
}

float readFloat32Le(const std::uint8_t* p)
{
    const std::uint32_t bits = readLe32(p);
    float value = 0.0F;
    static_assert(sizeof(value) == sizeof(bits), "float32 is required");
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

}  // namespace

ProtocolParser::ProtocolParser(FrameHandler handler)
    : handler_(std::move(handler))
{
    buffer_.reserve(kMaxFrameLength * 2U);
}

void ProtocolParser::feed(const std::uint8_t* data, std::size_t length)
{
    if (data == nullptr || length == 0U) {
        return;
    }
    stats_.input_bytes += length;
    buffer_.insert(buffer_.end(), data, data + length);
    parseAvailable();
}

void ProtocolParser::discardPrefix(std::size_t count)
{
    count = std::min(count, buffer_.size());
    stats_.discarded_bytes += count;
    buffer_.erase(buffer_.begin(), buffer_.begin() + static_cast<std::ptrdiff_t>(count));
}

void ProtocolParser::parseAvailable()
{
    for (;;) {
        if (buffer_.size() < 2U) {
            return;
        }

        static constexpr std::uint8_t kHeader[]{0x55U, 0xAAU};
        const auto header = std::search(buffer_.begin(), buffer_.end(),
                                        std::begin(kHeader), std::end(kHeader));
        if (header == buffer_.end()) {
            // 保留末尾的 0x55，防止下一次 feed 的第一个字节正好是 0xAA。
            const bool keep_last = buffer_.back() == 0x55U;
            discardPrefix(buffer_.size() - (keep_last ? 1U : 0U));
            return;
        }

        const auto prefix = static_cast<std::size_t>(std::distance(buffer_.begin(), header));
        if (prefix > 0U) {
            discardPrefix(prefix);
        }

        if (buffer_.size() < 4U) {
            return;
        }

        const std::size_t frame_length = readLe16(buffer_.data() + 2U);
        if (frame_length < kMinFrameLength || frame_length > kMaxFrameLength) {
            ++stats_.length_errors;
            discardPrefix(1U);
            continue;
        }
        if (buffer_.size() < frame_length) {
            return;
        }

        const std::uint16_t count = readLe16(buffer_.data() + 13U);
        const std::size_t expected_length = 19U + 4U * static_cast<std::size_t>(count);
        if (expected_length != frame_length) {
            ++stats_.length_errors;
            discardPrefix(1U);
            continue;
        }

        if (buffer_[frame_length - 2U] != 0x0DU ||
            buffer_[frame_length - 1U] != 0x0AU) {
            ++stats_.footer_errors;
            discardPrefix(1U);
            continue;
        }

        const std::size_t crc_offset = 15U + 4U * static_cast<std::size_t>(count);
        const std::uint16_t received_crc = readLe16(buffer_.data() + crc_offset);
        const std::uint16_t calculated_crc = crc16_ccitt_false(buffer_.data(), crc_offset);
        if (received_crc != calculated_crc) {
            ++stats_.crc_errors;
            discardPrefix(1U);
            continue;
        }

        ProtocolFrame frame;
        frame.device_id = buffer_[4U];
        frame.sample_frequency_hz = readLe32(buffer_.data() + 5U);
        frame.timestamp_ms = readLe32(buffer_.data() + 9U);
        frame.values.reserve(count);
        for (std::size_t i = 0; i < count; ++i) {
            frame.values.push_back(readFloat32Le(buffer_.data() + 15U + 4U * i));
        }

        ++stats_.valid_frames;
        if (frame.device_id == 0x01U) {
            ++stats_.iv_frames;
        } else if (frame.device_id == 0x02U) {
            ++stats_.ecl_frames;
        } else {
            ++stats_.unknown_device_frames;
        }

        if (handler_) {
            handler_(frame);
        }
        buffer_.erase(buffer_.begin(),
                      buffer_.begin() + static_cast<std::ptrdiff_t>(frame_length));
    }
}
