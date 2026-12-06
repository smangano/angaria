#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace angaria::detail
{
  // Count Unicode scalar values in well-formed UTF-8, including U+0000.
  inline std::optional<std::size_t> utf8_scalar_count(std::string_view text) noexcept
  {
    std::size_t count{};
    std::size_t cursor{};
    while (cursor < text.size())
    {
      const auto first = static_cast<unsigned char>(text[cursor++]);
      ++count;
      if (first < 0x80)
      {
        continue;
      }
      unsigned continuations{};
      std::uint32_t value{};
      std::uint32_t minimum{};
      if (first >= 0xc2 && first <= 0xdf)
      {
        continuations = 1;
        value = first & 0x1f;
        minimum = 0x80;
      }
      else if (first >= 0xe0 && first <= 0xef)
      {
        continuations = 2;
        value = first & 0x0f;
        minimum = 0x800;
      }
      else if (first >= 0xf0 && first <= 0xf4)
      {
        continuations = 3;
        value = first & 0x07;
        minimum = 0x10000;
      }
      else
      {
        return std::nullopt;
      }
      if (continuations > text.size() - cursor)
      {
        return std::nullopt;
      }
      for (unsigned index = 0; index != continuations; ++index)
      {
        const auto next = static_cast<unsigned char>(text[cursor++]);
        if ((next & 0xc0) != 0x80)
        {
          return std::nullopt;
        }
        value = (value << 6) | (next & 0x3f);
      }
      if (value < minimum || value > 0x10ffff || (value >= 0xd800 && value <= 0xdfff))
      {
        return std::nullopt;
      }
    }
    return count;
  }
}
