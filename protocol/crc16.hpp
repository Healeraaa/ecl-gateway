#pragma once

#include <cstddef>
#include <cstdint>

std::uint16_t crc16_ccitt_false(const std::uint8_t* data, std::size_t length);
