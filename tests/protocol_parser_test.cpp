#include "crc16.hpp"
#include "protocol_parser.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

namespace {

using Bytes = std::vector<std::uint8_t>;

int failures = 0;

void check(bool condition, const std::string& what)
{
    if (!condition) {
        std::cerr << "FAIL: " << what << "\n";
        ++failures;
    }
}

template <typename T, typename U>
void checkEqual(const T& actual, const U& expected, const std::string& what)
{
    if (!(actual == expected)) {
        std::cerr << "FAIL: " << what << " actual=" << actual
                  << " expected=" << expected << "\n";
        ++failures;
    }
}

void appendLe16(Bytes& out, std::uint16_t value)
{
    out.push_back(static_cast<std::uint8_t>(value & 0xFFU));
    out.push_back(static_cast<std::uint8_t>((value >> 8U) & 0xFFU));
}

void appendLe32(Bytes& out, std::uint32_t value)
{
    for (int shift = 0; shift < 32; shift += 8) {
        out.push_back(static_cast<std::uint8_t>((value >> shift) & 0xFFU));
    }
}

void appendFloat(Bytes& out, float value)
{
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    appendLe32(out, bits);
}

Bytes makeFrame(std::uint8_t deviceId,
                std::uint32_t sampleFrequencyHz,
                std::uint32_t timestampMs,
                const std::vector<float>& values)
{
    Bytes frame{0x55U, 0xAAU};
    appendLe16(frame, static_cast<std::uint16_t>(19U + 4U * values.size()));
    frame.push_back(deviceId);
    appendLe32(frame, sampleFrequencyHz);
    appendLe32(frame, timestampMs);
    appendLe16(frame, static_cast<std::uint16_t>(values.size()));
    for (float value : values) {
        appendFloat(frame, value);
    }
    appendLe16(frame, crc16_ccitt_false(frame.data(), frame.size()));
    frame.push_back(0x0DU);
    frame.push_back(0x0AU);
    return frame;
}

void feedOneByteAtATime(ProtocolParser& parser, const Bytes& bytes)
{
    for (std::uint8_t byte : bytes) {
        parser.feed(&byte, 1U);
    }
}

void testKnownCrc()
{
    const std::uint8_t input[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    checkEqual(crc16_ccitt_false(input, sizeof(input)), 0x29B1U,
               "CRC16-CCITT-FALSE known vector");
}

void testByteStreamFrame()
{
    const std::vector<float> values{0.1F, 1.2F, 0.2F, 1.3F};
    const Bytes frame = makeFrame(0x01U, 1000U, 12345U, values);

    std::vector<ProtocolFrame> received;
    ProtocolParser parser([&received](const ProtocolFrame& parsed) {
        received.push_back(parsed);
    });

    // Garbage in front, including a trailing 0x55 that must be retained.
    const std::uint8_t garbage[]{0x00U, 0x12U, 0x55U};
    parser.feed(garbage, sizeof(garbage));
    checkEqual(parser.bufferedBytes(), static_cast<std::size_t>(1U),
               "partial sync byte retained");
    feedOneByteAtATime(parser, frame);

    checkEqual(received.size(), static_cast<std::size_t>(1U), "one callback");
    if (received.size() == 1U) {
        checkEqual(received[0].device_id, 0x01U, "IV device_id");
        checkEqual(received[0].sample_frequency_hz, 1000U, "sample frequency");
        checkEqual(received[0].timestamp_ms, 12345U, "timestamp");
        check(received[0].values == values, "IV values");
    }

    const ParserStats& stats = parser.stats();
    checkEqual(stats.input_bytes, static_cast<std::uint64_t>(sizeof(garbage) + frame.size()),
               "input byte count");
    checkEqual(stats.valid_frames, static_cast<std::uint64_t>(1U), "valid frame count");
    checkEqual(stats.iv_frames, static_cast<std::uint64_t>(1U), "IV frame count");
    checkEqual(stats.ecl_frames, static_cast<std::uint64_t>(0U), "ECL frame count");
    checkEqual(stats.crc_errors, static_cast<std::uint64_t>(0U), "no CRC error");
    checkEqual(stats.length_errors, static_cast<std::uint64_t>(0U), "no length error");
    checkEqual(stats.footer_errors, static_cast<std::uint64_t>(0U), "no footer error");
    checkEqual(stats.unknown_device_frames, static_cast<std::uint64_t>(0U),
               "no unknown device");
    check(parser.bufferedBytes() == 0U, "buffer empty after valid frame");
}

void testMultipleFramesAndUnknownDevice()
{
    std::vector<ProtocolFrame> received;
    ProtocolParser parser([&received](const ProtocolFrame& parsed) {
        received.push_back(parsed);
    });

    const Bytes iv = makeFrame(0x01U, 1000U, 12345U, {0.1F, 1.2F});
    const Bytes ecl = makeFrame(0x02U, 2000U, 67890U, {0.5F, -1.25F, 3.5F});
    const Bytes unknown = makeFrame(0x7FU, 3000U, 999U, {42.0F});

    Bytes stream = iv;
    stream.insert(stream.end(), ecl.begin(), ecl.end());
    stream.insert(stream.end(), unknown.begin(), unknown.end());
    parser.feed(stream.data(), stream.size());

    checkEqual(received.size(), static_cast<std::size_t>(3U), "three callbacks");
    if (received.size() == 3U) {
        checkEqual(received[0].device_id, 0x01U, "first device");
        check(received[1].values == std::vector<float>({0.5F, -1.25F, 3.5F}),
              "ECL values");
        checkEqual(received[1].sample_frequency_hz, 2000U, "ECL frequency");
        checkEqual(received[1].timestamp_ms, 67890U, "ECL timestamp");
        checkEqual(received[2].device_id, 0x7FU, "unknown device id");
    }

    const ParserStats& stats = parser.stats();
    checkEqual(stats.valid_frames, static_cast<std::uint64_t>(3U), "three valid frames");
    checkEqual(stats.iv_frames, static_cast<std::uint64_t>(1U), "one IV");
    checkEqual(stats.ecl_frames, static_cast<std::uint64_t>(1U), "one ECL");
    checkEqual(stats.unknown_device_frames, static_cast<std::uint64_t>(1U),
               "one unknown device");
    checkEqual(stats.discarded_bytes, static_cast<std::uint64_t>(0U), "no discarded bytes");
}

void testCrcError()
{
    ProtocolParser parser;
    Bytes bad = makeFrame(0x01U, 1000U, 12345U, {0.1F, 1.2F});
    bad[15] ^= 0x01U;
    parser.feed(bad.data(), bad.size());
    checkEqual(parser.stats().valid_frames, static_cast<std::uint64_t>(0U),
               "CRC bad frame not valid");
    checkEqual(parser.stats().crc_errors, static_cast<std::uint64_t>(1U),
               "CRC error counted");
    checkEqual(parser.stats().length_errors, static_cast<std::uint64_t>(0U),
               "CRC bad frame has no length error");
    checkEqual(parser.stats().footer_errors, static_cast<std::uint64_t>(0U),
               "CRC bad frame has no footer error");

    const Bytes good = makeFrame(0x01U, 1000U, 12345U, {0.1F, 1.2F});
    parser.feed(good.data(), good.size());
    checkEqual(parser.stats().valid_frames, static_cast<std::uint64_t>(1U),
               "parser recovers after CRC error");
    checkEqual(parser.stats().crc_errors, static_cast<std::uint64_t>(1U),
               "CRC error remains counted after recovery");
}

void testFooterError()
{
    ProtocolParser parser;
    Bytes bad = makeFrame(0x01U, 1000U, 12345U, {0.1F, 1.2F});
    bad.back() = 0x00U;
    parser.feed(bad.data(), bad.size());
    checkEqual(parser.stats().valid_frames, static_cast<std::uint64_t>(0U),
               "footer bad frame not valid");
    checkEqual(parser.stats().footer_errors, static_cast<std::uint64_t>(1U),
               "footer error counted");

    const Bytes good = makeFrame(0x01U, 1000U, 12345U, {0.1F, 1.2F});
    parser.feed(good.data(), good.size());
    checkEqual(parser.stats().valid_frames, static_cast<std::uint64_t>(1U),
               "parser recovers after footer error");
    checkEqual(parser.stats().footer_errors, static_cast<std::uint64_t>(1U),
               "footer error remains counted after recovery");
}

void testLengthErrors()
{
    {
        ProtocolParser parser;
        const std::uint8_t malformed[]{0x55U, 0xAAU, 0x00U, 0x00U};
        parser.feed(malformed, sizeof(malformed));
        checkEqual(parser.stats().length_errors, static_cast<std::uint64_t>(1U),
                   "too-short frame length counted");
        const Bytes good = makeFrame(0x01U, 1000U, 12345U, {0.1F});
        parser.feed(good.data(), good.size());
        checkEqual(parser.stats().valid_frames, static_cast<std::uint64_t>(1U),
                   "parser recovers after too-short length");
    }
    {
        ProtocolParser parser;
        Bytes bad = makeFrame(0x01U, 1000U, 12345U, {0.1F, 1.2F});
        bad[13] = static_cast<std::uint8_t>(bad[13] + 1U);  // count no longer matches length
        parser.feed(bad.data(), bad.size());
        checkEqual(parser.stats().length_errors, static_cast<std::uint64_t>(1U),
                   "sample-count/length mismatch counted");
        const Bytes good = makeFrame(0x02U, 1000U, 12345U, {0.1F, 1.2F});
        parser.feed(good.data(), good.size());
        checkEqual(parser.stats().valid_frames, static_cast<std::uint64_t>(1U),
                   "parser recovers after count mismatch");
    }
}

void testMaxFrame()
{
    std::vector<float> values(2048U);
    for (std::size_t i = 0; i < values.size(); ++i) {
        values[i] = static_cast<float>(static_cast<int>(i) - 1024) / 8.0F;
    }
    const Bytes frame = makeFrame(0x02U, 4000U, 0xFFFFFFFFU, values);
    checkEqual(frame.size(), static_cast<std::size_t>(8211U), "max frame length");

    std::vector<ProtocolFrame> received;
    ProtocolParser parser([&received](const ProtocolFrame& parsed) {
        received.push_back(parsed);
    });
    for (std::size_t offset = 0; offset < frame.size(); offset += 7U) {
        parser.feed(frame.data() + offset, std::min<std::size_t>(7U, frame.size() - offset));
    }

    checkEqual(received.size(), static_cast<std::size_t>(1U), "one max frame callback");
    if (received.size() == 1U) {
        checkEqual(received[0].device_id, 0x02U, "max frame device");
        checkEqual(received[0].sample_frequency_hz, 4000U, "max frame frequency");
        checkEqual(received[0].timestamp_ms, 0xFFFFFFFFU, "max frame timestamp");
        check(received[0].values == values, "max frame values");
    }
    checkEqual(parser.stats().valid_frames, static_cast<std::uint64_t>(1U),
               "max frame valid");
    checkEqual(parser.stats().discarded_bytes, static_cast<std::uint64_t>(0U),
               "max frame no discards");
}

}  // namespace

int main()
{
    testKnownCrc();
    testByteStreamFrame();
    testMultipleFramesAndUnknownDevice();
    testCrcError();
    testFooterError();
    testLengthErrors();
    testMaxFrame();

    if (failures != 0) {
        std::cerr << "protocol_parser_test: " << failures << " failure(s)\n";
        return 1;
    }
    std::cout << "protocol_parser_test: PASS\n";
    return 0;
}
