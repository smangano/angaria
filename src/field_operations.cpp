#include "angaria/payload.h"

#include "angaria/detail/byte_operations.h"
#include "angaria/detail/error_support.h"
#include "angaria/detail/text_escaping.h"

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <new>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace angaria
{
  namespace
  {
    template <typename T, typename Operation>
    Result<T> bit_operation(Operation&& operation)
    {
      try
      {
        return operation();
      }
      catch (detail::CodecFailure& failure)
      {
        return std::move(failure._error);
      }
      catch (const std::bad_alloc&)
      {
        return Error{ErrorCode::CapacityExceeded, "Insufficient memory for bit mask operation", "bits.memory"};
      }
    }

    std::uint64_t narrow_mask(std::size_t width)
    {
      detail::codec_require(width >= 8 && width <= 64 && std::has_single_bit(width),
          ErrorCode::InvalidArgument, "bits.width", "BitFieldValue width must be 8, 16, 32, or 64 bits");
      return std::numeric_limits<std::uint64_t>::max() >> (64 - width);
    }

    template <typename T, typename Operation>
    Result<T> narrow_operation(std::size_t width, std::uint64_t value, Operation&& operation)
    {
      return bit_operation<T>([&]
      {
        const auto mask = narrow_mask(width);
        detail::codec_require((value & ~mask) == 0, ErrorCode::InvalidArgument,
            "bits.value", "Bit mask value exceeds the declared width");
        return operation(mask);
      });
    }

    void check_index(std::size_t index, std::size_t width)
    {
      detail::codec_require(index < width, ErrorCode::InvalidArgument, "bits.index", "Bit index is outside the mask width");
    }

    std::string_view hex_digits(std::string_view text, std::size_t width)
    {
      if (text.starts_with("0x") || text.starts_with("0X"))
      {
        text.remove_prefix(2);
      }
      detail::codec_require(!text.empty() && text.size() <= width / 4, ErrorCode::InvalidArgument,
          "bits.hex", "Hexadecimal digits must fit the declared bit width");
      return text;
    }

    std::uint64_t read_hex(std::string_view digits)
    {
      std::uint64_t value{};
      const auto end = digits.data() + digits.size();
      const auto parsed = std::from_chars(digits.data(), end, value, 16);
      detail::codec_require(parsed.ec == std::errc{} && parsed.ptr == end, ErrorCode::InvalidArgument,
          "bits.hex", "Bit mask text must contain only hexadecimal digits");
      return value;
    }

    std::string format_hex(std::span<const std::byte> bytes)
    {
      std::string text(2 + 2 * bytes.size(), '0');
      text[1] = 'x';
      std::size_t offset = 2;
      for (auto position = bytes.rbegin(); position != bytes.rend(); ++position)
      {
        const auto byte = std::to_integer<unsigned>(*position);
        text[offset++] = detail::hex_digit(byte >> 4);
        text[offset++] = detail::hex_digit(byte);
      }
      return text;
    }

    template <typename Mask>
    Result<Mask> wide_from_hex(std::string_view text)
    {
      return bit_operation<Mask>([&]
      {
        Mask result;
        auto digits = hex_digits(text, result._bytes.size() * 8);
        // The rightmost digits represent the least significant bytes.
        for (std::size_t offset = 0; !digits.empty(); offset += sizeof(std::uint64_t))
        {
          const auto count = std::min(digits.size(), 2 * sizeof(std::uint64_t));
          const auto chunk = digits.substr(digits.size() - count);
          detail::write_unsigned_le(result._bytes, offset, read_hex(chunk), (count + 1) / 2);
          digits.remove_suffix(count);
        }
        return result;
      });
    }

    Result<bool> wide_test(std::span<const std::byte> bytes, std::size_t index)
    {
      return bit_operation<bool>([&]
      {
        check_index(index, bytes.size() * 8);
        return (bytes[index / 8] & (std::byte{1} << (index % 8))) != std::byte{};
      });
    }

    OperationResult wide_set(std::span<std::byte> bytes, std::size_t index, bool value)
    {
      return bit_operation<std::monostate>([&]
      {
        check_index(index, bytes.size() * 8);
        auto& byte = bytes[index / 8];
        const auto bit = std::byte{1} << (index % 8);
        byte = value ? byte | bit : byte & ~bit;
        return std::monostate{};
      });
    }

    template <typename Operation>
    Result<BitFieldValue> narrow_bitwise(BitFieldValue left, BitFieldValue right, std::size_t width, Operation operation)
    {
      return narrow_operation<BitFieldValue>(width, left._value | right._value, [&](auto)
      {
        return BitFieldValue{operation(left._value, right._value)};
      });
    }

    template <typename Mask, typename Operation>
    Mask wide_bitwise(const Mask& left, const Mask& right, Operation operation)
    {
      Mask result;
      std::transform(left._bytes.begin(), left._bytes.end(), right._bytes.begin(), result._bytes.begin(), operation);
      return result;
    }

    template <typename Mask>
    Mask wide_not(const Mask& value)
    {
      Mask result;
      std::transform(value._bytes.begin(), value._bytes.end(), result._bytes.begin(), std::bit_not<>{});
      return result;
    }

    template <typename Mask>
    Mask wide_shift_left(const Mask& value, std::size_t count)
    {
      Mask result;
      const auto byteShift = count / 8;
      const auto bitShift = count % 8;
      if (byteShift >= value._bytes.size())
      {
        return result;
      }
      unsigned carry{};
      for (std::size_t source = 0; source < value._bytes.size() - byteShift; ++source)
      {
        const auto shifted = (std::to_integer<unsigned>(value._bytes[source]) << bitShift) | carry;
        result._bytes[source + byteShift] = static_cast<std::byte>(shifted & 0xff);
        carry = shifted >> 8;
      }
      return result;
    }

    template <typename Mask>
    Mask wide_shift_right(const Mask& value, std::size_t count)
    {
      Mask result;
      const auto byteShift = count / 8;
      const auto bitShift = count % 8;
      unsigned carry{};
      for (std::size_t end = value._bytes.size(); end > byteShift; --end)
      {
        const auto source = end - 1;
        const auto shifted = std::to_integer<unsigned>(value._bytes[source]) << (8 - bitShift);
        result._bytes[source - byteShift] = static_cast<std::byte>((shifted >> 8) | carry);
        carry = shifted & 0xff;
      }
      return result;
    }
  }

  Result<BitFieldValue> BitFieldValue::from_hex(std::string_view text, std::size_t width)
  {
    return narrow_operation<BitFieldValue>(width, 0, [&](auto)
    {
      return BitFieldValue{read_hex(hex_digits(text, width))};
    });
  }

  Result<std::string> BitFieldValue::to_hex(std::size_t width) const
  {
    return narrow_operation<std::string>(width, _value, [&](auto)
    {
      std::array<std::byte, sizeof(_value)> bytes;
      const auto output = std::span{bytes}.first(width / 8);
      detail::write_unsigned_le(output, 0, _value, output.size());
      return format_hex(output);
    });
  }

  Result<bool> BitFieldValue::test(std::size_t index, std::size_t width) const
  {
    return narrow_operation<bool>(width, _value, [&](auto)
    {
      check_index(index, width);
      return ((_value >> index) & 1) != 0;
    });
  }

  OperationResult BitFieldValue::set(std::size_t index, std::size_t width, bool value)
  {
    return narrow_operation<std::monostate>(width, _value, [&](auto)
    {
      check_index(index, width);
      const auto bit = std::uint64_t{1} << index;
      _value = value ? _value | bit : _value & ~bit;
      return std::monostate{};
    });
  }

  Result<BitFieldValue> BitFieldValue::bit_and(const BitFieldValue& other, std::size_t width) const
  {
    return narrow_bitwise(*this, other, width, std::bit_and<>{});
  }

  Result<BitFieldValue> BitFieldValue::bit_or(const BitFieldValue& other, std::size_t width) const
  {
    return narrow_bitwise(*this, other, width, std::bit_or<>{});
  }

  Result<BitFieldValue> BitFieldValue::bit_xor(const BitFieldValue& other, std::size_t width) const
  {
    return narrow_bitwise(*this, other, width, std::bit_xor<>{});
  }

  Result<BitFieldValue> BitFieldValue::bit_not(std::size_t width) const
  {
    return narrow_operation<BitFieldValue>(width, _value, [&](auto mask) { return BitFieldValue{_value ^ mask}; });
  }

  Result<BitFieldValue> BitFieldValue::shift_left(std::size_t count, std::size_t width) const
  {
    return narrow_operation<BitFieldValue>(width, _value, [&](auto mask)
    {
      return BitFieldValue{count < width ? (_value << count) & mask : 0};
    });
  }

  Result<BitFieldValue> BitFieldValue::shift_right(std::size_t count, std::size_t width) const
  {
    return narrow_operation<BitFieldValue>(width, _value, [&](auto)
    {
      return BitFieldValue{count < width ? _value >> count : 0};
    });
  }

  Result<BitField128Value> BitField128Value::from_hex(std::string_view text)
  {
    return wide_from_hex<BitField128Value>(text);
  }

  Result<std::string> BitField128Value::to_hex() const
  {
    return bit_operation<std::string>([&] { return format_hex(_bytes); });
  }

  Result<bool> BitField128Value::test(std::size_t index) const
  {
    return wide_test(_bytes, index);
  }

  OperationResult BitField128Value::set(std::size_t index, bool value)
  {
    return wide_set(_bytes, index, value);
  }

  Result<BitField128Value> BitField128Value::bit_and(const BitField128Value& other) const
  {
    return wide_bitwise(*this, other, std::bit_and<>{});
  }

  Result<BitField128Value> BitField128Value::bit_or(const BitField128Value& other) const
  {
    return wide_bitwise(*this, other, std::bit_or<>{});
  }

  Result<BitField128Value> BitField128Value::bit_xor(const BitField128Value& other) const
  {
    return wide_bitwise(*this, other, std::bit_xor<>{});
  }

  Result<BitField128Value> BitField128Value::bit_not() const
  {
    return wide_not(*this);
  }

  Result<BitField128Value> BitField128Value::shift_left(std::size_t count) const
  {
    return wide_shift_left(*this, count);
  }

  Result<BitField128Value> BitField128Value::shift_right(std::size_t count) const
  {
    return wide_shift_right(*this, count);
  }

  Result<BitField256Value> BitField256Value::from_hex(std::string_view text)
  {
    return wide_from_hex<BitField256Value>(text);
  }

  Result<std::string> BitField256Value::to_hex() const
  {
    return bit_operation<std::string>([&] { return format_hex(_bytes); });
  }

  Result<bool> BitField256Value::test(std::size_t index) const
  {
    return wide_test(_bytes, index);
  }

  OperationResult BitField256Value::set(std::size_t index, bool value)
  {
    return wide_set(_bytes, index, value);
  }

  Result<BitField256Value> BitField256Value::bit_and(const BitField256Value& other) const
  {
    return wide_bitwise(*this, other, std::bit_and<>{});
  }

  Result<BitField256Value> BitField256Value::bit_or(const BitField256Value& other) const
  {
    return wide_bitwise(*this, other, std::bit_or<>{});
  }

  Result<BitField256Value> BitField256Value::bit_xor(const BitField256Value& other) const
  {
    return wide_bitwise(*this, other, std::bit_xor<>{});
  }

  Result<BitField256Value> BitField256Value::bit_not() const
  {
    return wide_not(*this);
  }

  Result<BitField256Value> BitField256Value::shift_left(std::size_t count) const
  {
    return wide_shift_left(*this, count);
  }

  Result<BitField256Value> BitField256Value::shift_right(std::size_t count) const
  {
    return wide_shift_right(*this, count);
  }
} // namespace angaria
