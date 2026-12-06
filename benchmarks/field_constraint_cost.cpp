#include "angaria/payload.h"
#include "angaria/registry.h"
#include "build_version.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace
{
  using namespace angaria;
  using Clock = std::chrono::steady_clock;
  constexpr SchemaId schema{MessageType{1}, 1};
  constexpr std::uint64_t warmups = 20000;
  constexpr std::array<std::string_view, 3> operations{"encode_into", "decode", "validate"};
  constexpr std::array<unsigned char, 20> expectedBytes{
      0xd6, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
      0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x20, 0x00,
      0x41, 0x42, 0x43, 0x44};

  void require(bool success, std::string_view message)
  {
    if (!success)
    {
      throw std::runtime_error(std::string{message});
    }
  }

  template<typename T>
  T checked(Result<T> result)
  {
    if (const auto* error = std::get_if<Error>(&result))
    {
      throw std::runtime_error(error->_path + ": " + error->_message);
    }
    return std::get<T>(std::move(result));
  }

  std::uint64_t number(std::string_view text)
  {
    std::uint64_t value{};
    const auto converted = std::from_chars(text.data(), text.data() + text.size(), value);
    require(converted.ec == std::errc{} && converted.ptr == text.data() + text.size(), "Invalid numeric argument");
    return value;
  }

  template<typename Operation>
  std::uint64_t elapsed_ns(std::uint64_t count, const Operation& operation)
  {
    const auto start = Clock::now();
    for (std::uint64_t index = 0; index < count; ++index)
    {
      operation();
    }
    return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
  }

  BinaryPayloadCodec make_codec(bool bounds, bool pattern)
  {
    FieldDescriptor price{FieldId{0xee000001}, "Price", EFieldBase::BASE_INT64, 8};
    FieldDescriptor sequence{FieldId{0xee000002}, "Sequence", EFieldBase::BASE_UINT64, 8};
    FieldDescriptor code{FieldId{0xee000003}, "Code", EFieldBase::BASE_CHARS, 4};
    code._logical._kind = FieldLogicalKind::FixedAscii;
    if (bounds)
    {
      price._constraints._minimum = std::int64_t{-100};
      price._constraints._maximum = std::int64_t{100};
      sequence._constraints._minimum = std::uint64_t{9007199254740992};
      sequence._constraints._maximum = std::uint64_t{9007199254740994};
    }
    if (pattern)
    {
      code._constraints._pattern = "[A-Z]{4}";
    }

    RegistrySnapshot catalog;
    catalog._fields = {{price, {}}, {sequence, {}}, {code, {}}};
    catalog._messages.push_back({{schema, "Quote", {price._id, sequence._id, code._id}}, {}});
    return checked(BinaryPayloadCodec::from_snapshot(catalog, schema, expectedBytes.size()));
  }

  void measure(std::string_view lane, std::uint64_t count, std::uint64_t rotation)
  {
    const bool bounds = lane == "bounds" || lane == "combined";
    const bool pattern = lane == "pattern" || lane == "combined";
    require(lane == "plain" || bounds || pattern, "Unknown constraint benchmark lane");
    const auto codec = make_codec(bounds, pattern);
    const std::array<PayloadValue, 3> values{
        std::int64_t{-42}, std::uint64_t{9007199254740993}, FixedAsciiValue{"ABCD"}};
    const auto wire = std::as_bytes(std::span{expectedBytes});
    const auto original = checked(codec.encode(values));
    require(std::ranges::equal(original, wire), "The encoded fixture differs from independent wire bytes");
    require(std::ranges::equal(checked(codec.decode(wire)), values), "Fixture text or numeric values changed");
    if (bounds)
    {
      auto rejected = values;
      rejected[0] = std::int64_t{-101};
      require(std::holds_alternative<Error>(codec.encode(rejected)), "Bounded fixture admitted an invalid price");
    }
    if (pattern)
    {
      auto rejected = values;
      rejected[2] = FixedAsciiValue{"abcd"};
      require(std::holds_alternative<Error>(codec.encode(rejected)), "Patterned fixture admitted an invalid code");
    }

    std::array<std::byte, expectedBytes.size()> output{};
    const auto encode = [&] { checked(codec.encode_into(values, output)); };
    const auto decode = [&] { require(checked(codec.decode(wire)).size() == values.size(), "Decoded Field count changed"); };
    const auto validate = [&] { checked(codec.validate(wire)); };
    std::array<std::uint64_t, operations.size()> times{};
    const auto time = [&](std::size_t index, const auto& operation)
    {
      elapsed_ns(warmups, operation);
      times[index] = elapsed_ns(count, operation);
    };
    for (std::size_t iteration = 0; iteration < operations.size(); ++iteration)
    {
      switch ((iteration + rotation) % operations.size())
      {
      case 0: time(0, encode); break;
      case 1: time(1, decode); break;
      case 2: time(2, validate); break;
      }
    }
    require(std::ranges::equal(output, wire), "Caller-buffer output differs from the expected bytes");
    std::uint64_t fingerprint = 14695981039346656037ULL;
    for (const auto byte : original)
    {
      fingerprint ^= std::to_integer<unsigned char>(byte);
      fingerprint *= 1099511628211ULL;
    }
    std::cout << "{\"version\":\"" << detail::framework_version << "\",\"workload\":\"" << lane
              << "\",\"fields\":" << values.size() << ",\"payload_bytes\":" << wire.size()
              << ",\"value_bytes\":" << sizeof(PayloadValue) << ",\"fingerprint\":" << fingerprint
              << ",\"operations\":" << count << ",\"warmups\":" << warmups << ",\"rotation\":" << rotation
              << ",\"elapsed_ns\":{";
    for (std::size_t index = 0; index < times.size(); ++index)
    {
      require(times[index] != 0, "Timing clock did not advance");
      if (index != 0)
      {
        std::cout << ',';
      }
      std::cout << '"' << operations[index] << "\":" << times[index];
    }
    std::cout << "}}\n";
  }
}

int main(int argc, char** argv)
{
  try
  {
    require(argc == 4, "Usage: angaria_field_constraint_cost <plain|bounds|pattern|combined> <iterations> <rotation>");
    const auto count = number(argv[2]);
    const auto rotation = number(argv[3]);
    require(count != 0 && rotation < operations.size(), "Use a positive iteration count and rotation 0 through 2");
    measure(argv[1], count, rotation);
  }
  catch (const std::exception& error)
  {
    std::cerr << "field_constraint_cost: " << error.what() << '\n';
    return 1;
  }
}
