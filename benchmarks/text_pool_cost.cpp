// Measure preinterned Binary payloads and text pool mutation separately.
#include "angaria/payload.h"
#include "angaria/runtime.h"
#include "angaria/text_pools.h"
#include "build_version.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace
{
  using namespace angaria;
  using Clock = std::chrono::steady_clock;

  constexpr std::array<std::string_view, 7> operation_names{
      "encode_into", "decode", "validate", "intern_symbol_fresh", "intern_symbol_duplicate",
      "intern_string_fresh", "intern_string_duplicate"};
  constexpr std::size_t codec_operations = 3;
  constexpr std::uint64_t codec_warmups = 20000;
  constexpr std::string_view sample_symbol = "route-999999-\xc3\xa9";
  constexpr std::string_view sample_string =
      "Description for route 999999 with UTF-8 \xe2\x82\xac and an owning decoded string.";
  // The second Symbol and third string each use a little-endian ordinal.
  constexpr std::array<std::byte, 12> wire{
      std::byte{2}, {}, {}, {}, std::byte{3}, {}, {}, {}, {}, {}, {}, {}};

  void require(bool ok, std::string_view message)
  {
    if (!ok)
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
    const auto end = text.data() + text.size();
    const auto parsed = std::from_chars(text.data(), end, value);
    require(parsed.ec == std::errc{} && parsed.ptr == end, "Expected an unsigned integer");
    return value;
  }

  std::uint64_t fingerprint()
  {
    std::uint64_t result = 14695981039346656037ULL;
    for (const auto byte : wire)
    {
      result ^= std::to_integer<std::uint8_t>(byte);
      result *= 1099511628211ULL;
    }
    return result;
  }

  template<typename Operation>
  std::uint64_t run(std::uint64_t iterations, const Operation& operation)
  {
    const auto start = Clock::now();
    for (std::uint64_t index = 0; index < iterations; ++index)
    {
      operation(index);
    }
    return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
  }

  BinaryPayloadCodec make_codec(Registry registry)
  {
    FieldLogicalMetadata symbol{FieldLogicalKind::Symbol};
    symbol._textLimit = 64;
    FieldLogicalMetadata string{FieldLogicalKind::Utf8String};
    string._textLimit = 128;
    const auto label = checked(registry.register_field(
        {FieldId{0xee000001}, "Label", EFieldBase::BASE_SYMBOL, 4, {}, std::move(symbol)}));
    const auto description = checked(registry.register_field(
        {FieldId{0xee000002}, "Description", EFieldBase::BASE_STRING, 8, {}, std::move(string)}));
    const auto schema = checked(registry.register_message({{MessageType{1}, 1}, "Sample", {label, description}}));
    return checked(BinaryPayloadCodec::from_registry(registry, schema, wire.size()));
  }

  void measure(const std::filesystem::path& directory, std::uint64_t codecIterations,
               std::uint64_t internIterations, std::uint64_t rotation)
  {
    SessionOptions options;
    options._directory = directory;
    options._name = "Text pool cost";
    const auto poolEntries = internIterations + 3;
    // The administrative ceiling covers the fixed pool reservations as well as metadata.
    options._maxLogBytes = 1024 * 1024 + poolEntries * 512;
    options._limits = CapacityLimits::empty().tasks(1).fields(2).message_schemas(1)
        .symbols(static_cast<std::uint32_t>(internIterations + 2)).string_pool_bytes(poolEntries * 128);
    auto created = checked(Session::create(options, TaskDescriptor{"Setup"}));
    auto pools = checked(created._session.text_pools());
    checked(pools.intern_symbol("reserved"));
    checked(pools.intern_string("first"));
    checked(pools.intern_string("second"));
    const auto symbol = checked(pools.intern_symbol(sample_symbol));
    const auto string = checked(pools.intern_string(sample_string));
    require(symbol._value == 2 && string._value == 3, "Fixture references changed");

    const auto codec = make_codec(created._creator.registry());
    const std::vector<PayloadValue> values{SymbolValue{std::string{sample_symbol}},
                                           Utf8StringValue{std::string{sample_string}}};
    const auto encoded = checked(codec.encode(values));
    require(std::ranges::equal(encoded, wire), "The encoded fixture differs from the expected bytes");
    require(checked(codec.decode(wire)) == values, "The expected bytes did not round-trip the text");

    std::array<std::byte, wire.size()> output{};
    const auto encode = [&](auto) { checked(codec.encode_into(values, output)); };
    const auto decode = [&](auto) {
      require(checked(codec.decode(wire)).size() == values.size(), "Decoded Field count changed");
    };
    const auto validate = [&](auto) { checked(codec.validate(wire)); };
    const std::array iterations{codecIterations, codecIterations, codecIterations,
                                internIterations, internIterations, internIterations, internIterations};
    std::array<std::uint64_t, operation_names.size()> elapsed{};
    const auto time = [&](std::size_t index, std::uint64_t warmups, const auto& operation) {
      if (warmups != 0)
      {
        run(warmups, operation);
      }
      elapsed[index] = run(iterations[index], operation);
      require(elapsed[index] != 0, "Clock did not advance");
    };
    for (std::size_t index = 0; index < codec_operations; ++index)
    {
      switch ((index + rotation) % codec_operations)
      {
        case 0:
          time(0, codec_warmups, encode);
          break;
        case 1:
          time(1, codec_warmups, decode);
          break;
        case 2:
          time(2, codec_warmups, validate);
          break;
      }
    }
    require(output == wire, "Caller-buffer encoding differs from the expected bytes");
    require(checked(codec.decode(output)) == values, "Caller-buffer output did not round-trip the text");

    // Generate all unique values outside the timed loops, with the same UTF-8
    // byte lengths as the duplicate workloads.
    std::vector<std::string> symbols;
    std::vector<std::string> strings;
    symbols.reserve(internIterations);
    strings.reserve(internIterations);
    for (std::uint64_t index = 0; index < internIterations; ++index)
    {
      const auto suffix = std::to_string(100000 + index);
      symbols.push_back("route-" + suffix + "-\xc3\xa9");
      strings.push_back("Description for route " + suffix + " with UTF-8 \xe2\x82\xac and an owning decoded string.");
    }
    const auto duplicateWarmups = std::min<std::uint64_t>(internIterations, 2000);
    time(4, duplicateWarmups, [&](auto) {
      require(checked(pools.intern_symbol(sample_symbol)) == symbol, "Duplicate Symbol reference changed");
    });
    time(6, duplicateWarmups, [&](auto) {
      require(checked(pools.intern_string(sample_string)) == string, "Duplicate string reference changed");
    });
    time(3, 0, [&](std::uint64_t index) {
      const auto reference = checked(pools.intern_symbol(symbols[index]));
      require(reference._value == index + 3, "Fresh Symbol reference was not unique");
    });
    time(5, 0, [&](std::uint64_t index) {
      const auto reference = checked(pools.intern_string(strings[index]));
      require(reference._value == index + 4, "Fresh string reference was not unique");
    });
    const auto usage = checked(pools.usage());
    require(usage._symbols == internIterations + 2 && usage._strings == internIterations + 3,
            "Text pool counts did not match fixture plus insertions");
    require(checked(codec.decode(wire)) == values, "Growth changed the original references");

    const auto print_map = [](const auto& counts) {
      for (std::size_t index = 0; index < operation_names.size(); ++index)
      {
        if (index != 0)
        {
          std::cout << ',';
        }
        std::cout << '"' << operation_names[index] << "\":" << counts[index];
      }
    };
    std::cout << "{\"version\":\"" << detail::framework_version << "\",\"fixture\":{\"id\":\"symbol-string-v1\""
              << ",\"payload_bytes\":" << wire.size() << ",\"text_bytes\":" << sample_symbol.size() + sample_string.size()
              << ",\"symbol_bytes\":" << sample_symbol.size() << ",\"string_bytes\":" << sample_string.size()
              << ",\"fingerprint\":" << fingerprint() << "},\"rotation\":" << rotation
              << ",\"codec_warmups\":" << codec_warmups << ",\"duplicate_warmups\":" << duplicateWarmups
              << ",\"iterations\":{";
    print_map(iterations);
    std::cout << "},\"elapsed_ns\":{";
    print_map(elapsed);
    std::cout << "}}\n";
  }
}

int main(int argc, char** argv)
{
  try
  {
    require(argc == 5, "Usage: text_pool_cost <fresh-session-directory> <codec-iterations> <intern-iterations> <rotation>");
    const auto codecIterations = number(argv[2]);
    const auto internIterations = number(argv[3]);
    const auto rotation = number(argv[4]);
    require(codecIterations != 0 && internIterations != 0 && internIterations <= 100000 && rotation < codec_operations,
            "Expected positive iteration counts, up to 100000 interns and rotation 0 through 2");
    measure(argv[1], codecIterations, internIterations, rotation);
  }
  catch (const std::exception& error)
  {
    std::cerr << "text_pool_cost: " << error.what() << '\n';
    return 1;
  }
}
