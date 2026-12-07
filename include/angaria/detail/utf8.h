#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace angaria::detail
{
  // Append the UTF-8 encoding of an already validated Unicode scalar value.
  inline void append_utf8_scalar(std::string& output, std::uint32_t scalar)
  {
    const auto continuation = [&output](std::uint32_t part)
    {
      output.push_back(static_cast<char>(0x80u | (part & 0x3fu)));
    };
    if (scalar <= 0x7fu)
    {
      output.push_back(static_cast<char>(scalar));
    }
    else if (scalar <= 0x7ffu)
    {
      output.push_back(static_cast<char>(0xc0u | (scalar >> 6)));
      continuation(scalar);
    }
    else if (scalar <= 0xffffu)
    {
      output.push_back(static_cast<char>(0xe0u | (scalar >> 12)));
      continuation(scalar >> 6);
      continuation(scalar);
    }
    else
    {
      output.push_back(static_cast<char>(0xf0u | (scalar >> 18)));
      continuation(scalar >> 12);
      continuation(scalar >> 6);
      continuation(scalar);
    }
  }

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
