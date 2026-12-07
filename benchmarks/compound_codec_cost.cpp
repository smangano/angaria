// Measure successful local codec operations separately from Session and IPC.
#include "angaria/payload.h"
#include "build_version.h"

#include <array>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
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
  constexpr SchemaId sample_schema{MessageType{1}, 1};

  constexpr std::array<std::string_view, 3> operation_names{"encode_into", "decode", "validate"};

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

  struct Workload
  {
    RegistrySnapshot _definitions;
    MessageDescriptor _message{sample_schema, "Sample"};
    std::vector<PayloadValue> _values;

    FieldId define(EFieldBase base, std::uint32_t width, FieldLogicalMetadata logical = {})
    {
      const auto index = _definitions._fields.size();
      const auto id = FieldId{static_cast<std::uint32_t>(0xee000001 + index)};
      _definitions._fields.push_back({{id, "Value" + std::to_string(index), base, width, {},
                                        std::move(logical)}, {}});
      return id;
    }

    void add(EFieldBase base, std::uint32_t width, PayloadValue value, FieldLogicalMetadata logical = {})
    {
      _message._fields.push_back(define(base, width, std::move(logical)));
      _values.push_back(std::move(value));
    }

    BinaryPayloadCodec build_codec()
    {
      _definitions._messages.push_back({_message, {}});
      return checked(BinaryPayloadCodec::from_snapshot(_definitions, sample_schema, 4096));
    }
  };

  Workload words(std::uint32_t count)
  {
    Workload workload;
    for (std::uint32_t index = 0; index < count; ++index)
    {
      workload.add(EFieldBase::BASE_UINT64, 8, std::uint64_t{0x0102030405060780} + index);
    }
    return workload;
  }

  Workload logical_fields()
  {
    auto workload = words(6);
    workload.add(EFieldBase::BASE_BYTE, 1, true, {FieldLogicalKind::Boolean});
    workload.add(EFieldBase::BASE_UINT16, 2, BitFieldValue{0x4001}, {FieldLogicalKind::Bits});
    workload.add(EFieldBase::BASE_BYTE, 1, EnumValue{std::uint8_t{2}},
                 {FieldLogicalKind::Enumeration, {{"Open", std::uint64_t{1}}, {"Closed", std::uint64_t{2}}}});
    workload.add(EFieldBase::BASE_CHARS, 12, FixedAsciiValue{"Order sample"}, {FieldLogicalKind::FixedAscii});
    return workload;
  }

#ifndef ANGARIA_COMPOUND_CODEC_BASELINE
  Workload compound_fields()
  {
    const auto metadata = [](FieldLogicalKind kind, std::initializer_list<FieldId> children,
                             std::uint32_t count = 0)
    {
      FieldLogicalMetadata logical;
      logical._kind = kind;
      logical._compoundFields = children;
      logical._compoundCount = count;
      return logical;
    };
    Workload workload;
    const auto counter = workload.define(EFieldBase::BASE_UINT64, 8);
    const auto small = workload.define(EFieldBase::BASE_UINT16, 2);
    const auto enabled = workload.define(EFieldBase::BASE_BYTE, 1, {FieldLogicalKind::Boolean});
    const auto code = workload.define(EFieldBase::BASE_BYTE, 1);
    const auto time = workload.define(EFieldBase::BASE_UINT32, 4);
    const auto flags = workload.define(EFieldBase::BASE_BYTES, 4,
                                       metadata(FieldLogicalKind::Tuple, {small, enabled, code}));
    const auto times = workload.define(EFieldBase::BASE_BYTES, 12,
                                       metadata(FieldLogicalKind::Array, {time}, 3));

    ArrayValue counters;
    for (std::uint32_t index = 0; index < 4; ++index)
    {
      counters._elements.emplace_back(std::uint64_t{0x0102030405060780} + index);
    }
    workload.add(EFieldBase::BASE_BYTES, 32, std::move(counters), metadata(FieldLogicalKind::Array, {counter}, 4));
    workload.add(EFieldBase::BASE_BYTES, 16,
                 TupleValue{{ArrayValue{{std::uint32_t{1000}, std::uint32_t{2000}, std::uint32_t{3000}}},
                             TupleValue{{std::uint16_t{40}, true, std::uint8_t{255}}}}},
                 metadata(FieldLogicalKind::Tuple, {times, flags}));
    const TupleValue firstRow{{std::uint64_t{9001}, TupleValue{{std::uint16_t{5}, true, std::uint8_t{1}}}}};
    const TupleValue secondRow{{std::uint64_t{9002}, TupleValue{{std::uint16_t{9}, false, std::uint8_t{2}}}}};
    workload.add(EFieldBase::BASE_BYTES, 64, GroupValue{{firstRow, secondRow}},
                 metadata(FieldLogicalKind::RepeatingGroup, {counter, flags}, 5));
    return workload;
  }
#endif

  std::uint64_t number(std::string_view text)
  {
    std::uint64_t value{};
    const auto end = text.data() + text.size();
    const auto parsed = std::from_chars(text.data(), end, value);
    require(parsed.ec == std::errc{} && parsed.ptr == end, "Expected an unsigned integer");
    return value;
  }

  std::uint64_t fingerprint(const std::vector<std::byte>& bytes)
  {
    // A stable check of the full encoded fixture, outside the timed loops.
    std::uint64_t result = 14695981039346656037ULL;
    for (const auto byte : bytes)
    {
      result ^= std::to_integer<std::uint8_t>(byte);
      result *= 1099511628211ULL;
    }
    return result;
  }

  template<typename Operation>
  std::uint64_t run(std::uint64_t operations, const Operation& operation)
  {
    const auto start = Clock::now();
    for (std::uint64_t index = 0; index < operations; ++index)
    {
      operation();
    }
    return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
  }

  void measure(std::string_view workloadName, Workload workload, std::uint64_t operations, std::uint64_t rotation)
  {
    constexpr std::uint64_t warmups = 50000;
    const auto codec = workload.build_codec();
    const auto& values = workload._values;
    const auto original = checked(codec.encode(values));
    require(checked(codec.decode(original)) == values, "Input fixture failed full round trip");
    std::vector<std::byte> output(original.size());
    const auto encode = [&] { checked(codec.encode_into(values, output)); };
    const auto decode = [&] {
      require(checked(codec.decode(original)).size() == values.size(), "Decoded value count changed");
    };
    const auto validate = [&] { checked(codec.validate(original)); };
    std::array<std::uint64_t, operation_names.size()> elapsed{};
    const auto time = [&](std::size_t index, const auto& operation) {
      run(warmups, operation);
      elapsed[index] = run(operations, operation);
      require(elapsed[index] > 0, "Clock did not advance");
    };
    for (std::size_t index = 0; index < elapsed.size(); ++index)
    {
      switch ((index + rotation) % elapsed.size())
      {
        case 0:
          time(0, encode);
          break;
        case 1:
          time(1, decode);
          break;
        case 2:
          time(2, validate);
          break;
        default:
          throw std::logic_error("Unknown benchmark operation");
      }
    }
    require(output == original, "Caller-buffer and owning encoders disagree");
    require(checked(codec.decode(output)) == values, "Output did not round trip every value");
    std::cout << "{\"version\":\"" << detail::framework_version << "\",\"workload\":\"" << workloadName
              << "\",\"fields\":" << values.size() << ",\"payload_bytes\":" << original.size()
              << ",\"value_bytes\":" << sizeof(PayloadValue) << ",\"fingerprint\":" << fingerprint(original)
              << ",\"operations\":" << operations << ",\"warmups\":" << warmups
              << ",\"rotation\":" << rotation << ",\"elapsed_ns\":{";
    for (std::size_t index = 0; index < elapsed.size(); ++index)
    {
      if (index != 0)
      {
        std::cout << ',';
      }
      std::cout << '"' << operation_names[index] << "\":" << elapsed[index];
    }
    std::cout << "}}\n";
  }
}

int main(int argc, char** argv)
{
  try
  {
    require(argc == 4, "Usage: compound_codec_cost <words|logical|words-112|compound> <operations> <rotation>");
    const std::string_view workload = argv[1];
    const auto operations = number(argv[2]);
    const auto rotation = number(argv[3]);
    require(operations != 0 && rotation < operation_names.size(), "Bad operation count or rotation");
    if (workload == "words")
    {
      measure(workload, words(8), operations, rotation);
    }
    else if (workload == "logical")
    {
      measure(workload, logical_fields(), operations, rotation);
    }
#ifndef ANGARIA_COMPOUND_CODEC_BASELINE
    else if (workload == "words-112")
    {
      measure(workload, words(14), operations, rotation);
    }
    else if (workload == "compound")
    {
      measure(workload, compound_fields(), operations, rotation);
    }
#endif
    else
    {
      throw std::runtime_error("Unknown benchmark workload");
    }
    return 0;
  }
  catch (const std::exception& error)
  {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
