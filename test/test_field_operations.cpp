// Checked operations on the public bit-mask values preserve the fixed Binary
// representation. Expectations use explicit magnitudes and canonical bytes.
#include "angaria/payload.h"

#include "result_assertions.h"
#include "result_helpers.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <type_traits>
#include <variant>

namespace
{
  using namespace angaria;
  using test_support::expect_error;
  using test_support::require_value;

  template <typename T>
  void expect_mask_error(const Result<T>& result, std::string_view path)
  {
    expect_error(result, ErrorCode::InvalidArgument);
    if (const auto* error = std::get_if<Error>(&result))
    {
      EXPECT_EQ(error->_path, path);
    }
  }

  static_assert(std::is_aggregate_v<BitFieldValue> && sizeof(BitFieldValue) == 8);
  static_assert(std::is_aggregate_v<BitField128Value> && sizeof(BitField128Value) == 16);
  static_assert(std::is_aggregate_v<BitField256Value> && sizeof(BitField256Value) == 32);

  TEST(BitFieldOperations, NarrowMasksUseTheDeclaredFieldWidth)
  {
    auto enabled = require_value(BitFieldValue::from_hex("0X12a5", 16));
    EXPECT_EQ(require_value(enabled.to_hex(16)), "0x12a5");
    EXPECT_TRUE(require_value(enabled.test(7, 16)));
    EXPECT_FALSE(require_value(enabled.test(15, 16)));
    require_value(enabled.set(15, 16));
    require_value(enabled.set(0, 16, false));
    EXPECT_EQ(enabled, BitFieldValue{0x92a4});

    const BitFieldValue allowed{0x90f0};
    EXPECT_EQ(require_value(enabled.bit_and(allowed, 16)), BitFieldValue{0x90a0});
    EXPECT_EQ(require_value(enabled.bit_or(allowed, 16)), BitFieldValue{0x92f4});
    EXPECT_EQ(require_value(enabled.bit_xor(allowed, 16)), BitFieldValue{0x0254});
    EXPECT_EQ(require_value(enabled.bit_not(16)), BitFieldValue{0x6d5b});
    EXPECT_EQ(require_value(enabled.shift_left(3, 16)), BitFieldValue{0x9520});
    EXPECT_EQ(require_value(enabled.shift_right(3, 16)), BitFieldValue{0x1254});

    EXPECT_EQ(require_value(require_value(BitFieldValue::from_hex("a", 8)).to_hex(8)), "0x0a");
    EXPECT_EQ(require_value(BitFieldValue{0x12345678}.to_hex(32)), "0x12345678");
    auto fullWord = require_value(BitFieldValue::from_hex("8000000000000001", 64));
    EXPECT_TRUE(require_value(fullWord.test(63, 64)));
    EXPECT_EQ(require_value(fullWord.shift_left(64, 64)), BitFieldValue{});
    EXPECT_EQ(require_value(fullWord.shift_right(63, 64)), BitFieldValue{1});
  }

  TEST(BitFieldOperations, InvalidNarrowOperandsPreserveTheOriginalValue)
  {
    auto narrow = BitFieldValue{0x80};
    expect_mask_error(narrow.set(8, 8), "bits.index");
    expect_mask_error(narrow.set(0, 128), "bits.width");
    expect_mask_error(narrow.bit_and(BitFieldValue{0x100}, 8), "bits.value");
    EXPECT_EQ(narrow, BitFieldValue{0x80});

    // Reject unused high bits even if the selected operation would erase them.
    auto highBit = BitFieldValue{0x100};
    expect_mask_error(highBit.set(0, 8), "bits.value");
    expect_mask_error(highBit.shift_left(8, 8), "bits.value");
    EXPECT_EQ(highBit, BitFieldValue{0x100});
  }

  TEST(BitFieldOperations, WideMasksCombineBitsAcrossTheWholeValue)
  {
    auto left = require_value(BitField128Value::from_hex("8000000000000000" "00000000000000a5"));
    const auto right = require_value(BitField128Value::from_hex("0100000000000000" "000000000000003c"));
    EXPECT_EQ(left._bytes.front(), std::byte{0xa5});
    EXPECT_EQ(left._bytes.back(), std::byte{0x80});
    EXPECT_TRUE(require_value(left.test(127)));
    EXPECT_FALSE(require_value(left.test(8)));
    EXPECT_EQ(require_value(require_value(left.bit_and(right)).to_hex()), "0x0000000000000000" "0000000000000024");
    EXPECT_EQ(require_value(require_value(left.bit_or(right)).to_hex()), "0x8100000000000000" "00000000000000bd");
    EXPECT_EQ(require_value(require_value(left.bit_xor(right)).to_hex()), "0x8100000000000000" "0000000000000099");
    EXPECT_EQ(require_value(require_value(left.bit_not()).to_hex()), "0x7fffffffffffffff" "ffffffffffffff5a");
    require_value(left.set(127, false));
    require_value(left.set(8));
    EXPECT_EQ(require_value(left.to_hex()), "0x0000000000000000" "00000000000001a5");
  }

  TEST(BitFieldOperations, ShiftsMoveBitsAcrossBytesAndDiscardBitsAtBothEnds)
  {
    const auto endpoints = require_value(BitField256Value::from_hex(
        "8000000000000000" "0000000000000000" "0000000000000000" "0000000000000081"));
    EXPECT_EQ(require_value(require_value(endpoints.shift_left(1)).to_hex()),
        "0x0000000000000000" "0000000000000000" "0000000000000000" "0000000000000102");
    EXPECT_EQ(require_value(require_value(endpoints.shift_right(1)).to_hex()),
        "0x4000000000000000" "0000000000000000" "0000000000000000" "0000000000000040");
    EXPECT_EQ(require_value(require_value(endpoints.shift_left(71)).to_hex()),
        "0x0000000000000000" "0000000000000000" "0000000000004080" "0000000000000000");
    EXPECT_EQ(require_value(require_value(endpoints.shift_right(248)).to_hex()),
        "0x0000000000000000" "0000000000000000" "0000000000000000" "0000000000000080");
    EXPECT_EQ(require_value(endpoints.shift_left(0)), endpoints);
    EXPECT_EQ(require_value(endpoints.shift_right(0)), endpoints);
    EXPECT_EQ(require_value(endpoints.shift_left(256)), BitField256Value{});
    EXPECT_EQ(require_value(endpoints.shift_right(std::numeric_limits<std::size_t>::max())), BitField256Value{});

    // A complete byte shift carries a bit over the first 64 bits of a 128-bit mask.
    const auto boundary = require_value(BitField128Value::from_hex("0800000000000000"));
    const auto shifted = require_value(boundary.shift_left(8));
    EXPECT_TRUE(require_value(shifted.test(67)));
    EXPECT_EQ(require_value(shifted.shift_right(8)), boundary);
  }

  TEST(BitFieldOperations, HexInputChecksSyntaxAndWidthBeforeProducingAMask)
  {
    for (const auto text : {std::string_view{""}, std::string_view{"0X"}, std::string_view{" abc"},
                            std::string_view{"abc "}, std::string_view{"-a"}, std::string_view{"+a"},
                            std::string_view{"0x1g"}, std::string_view{"1\0f", 3}})
    {
      expect_mask_error(BitFieldValue::from_hex(text, 16), "bits.hex");
      expect_mask_error(BitField128Value::from_hex(text), "bits.hex");
      expect_mask_error(BitField256Value::from_hex(text), "bits.hex");
    }
    expect_mask_error(BitFieldValue::from_hex("100", 8), "bits.hex");
    expect_mask_error(BitField128Value::from_hex(std::string(33, 'f')), "bits.hex");
    expect_mask_error(BitField256Value::from_hex(std::string(65, 'f')), "bits.hex");
    const auto odd = require_value(BitField256Value::from_hex("0XABC"));
    EXPECT_EQ(require_value(odd.to_hex()), "0x0000000000000000" "0000000000000000" "0000000000000000" "0000000000000abc");

    auto mutableMask = odd;
    expect_mask_error(mutableMask.set(256), "bits.index");
    expect_mask_error(mutableMask.test(std::numeric_limits<std::size_t>::max()), "bits.index");
    EXPECT_EQ(mutableMask, odd);
  }
}
