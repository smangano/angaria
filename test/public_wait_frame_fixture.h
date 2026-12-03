#pragma once

#include "angaria/message.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace angaria::test_support
{
  // Shared application bytes and expected header fields for the parent and
  // exec worker. The two processes exchange only control and identity.
  inline constexpr SchemaId wait_frame_schema{MessageType{2}, 1};
  inline constexpr std::size_t wait_frame_max = 33;
  inline constexpr std::uint32_t wait_frame_flags = 0x12345678;
  inline constexpr auto wait_frame_bytes = []
  {
    std::array<std::byte, wait_frame_max + 1> bytes{std::byte{0xa1}, std::byte{0}, std::byte{0x7e}};
    bytes[32] = std::byte{0xc5};
    bytes[33] = std::byte{0xff};
    return bytes;
  }();
}
