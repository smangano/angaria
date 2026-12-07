// Compare owning serialization with the same schema and values in each lane.
#include "angaria/serialization.h"
#include "build_version.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

namespace
{
  using namespace angaria;
  using Clock = std::chrono::steady_clock;

  constexpr SchemaId sample_schema{MessageType{1}, 1};
  constexpr std::uint64_t warmups = 5000;
  constexpr std::array<std::byte, 33> expected_binary{
      // UInt64(42), Float64(12.5), and the four ASCII bytes.
      std::byte{42}, {}, {}, {}, {}, {}, {}, {},
      {}, {}, {}, {}, {}, {}, std::byte{0x29}, std::byte{0x40},
      std::byte{'A'}, std::byte{','}, std::byte{'&'}, std::byte{'<'},
      // Group count 2, two three-byte rows, and one zeroed inactive row.
      std::byte{2}, {}, {}, {}, std::byte{5}, {}, std::byte{1}, std::byte{9}, {}, {}, {}, {}, {}};
  constexpr std::string_view expected_json = R"([42,12.5,"A,&<",[[[5,true]],[[9,false]]]])";
  constexpr std::string_view expected_xml =
      "<message><number>42</number><number>12.5</number><string>&quot;A,&amp;&lt;&quot;</string>"
      "<array><array><array><number>5</number><boolean>true</boolean></array></array>"
      "<array><array><number>9</number><boolean>false</boolean></array></array></array></message>";
  constexpr std::string_view expected_csv = R"(42,12.5,"""A,&<""","[[[5,true]],[[9,false]]]")" "\r\n";
  constexpr std::string_view expected_text =
      "\"OrderId\"=42\n\"Price\"=12.5\n\"Tag\"=\"A,&<\"\n\"Levels\"=[[[5,true]],[[9,false]]]\n";

  struct TextLane
  {
    std::string_view _name;
    PayloadFormat _format;
    std::string_view _expected;
  };

  constexpr std::array text_lanes{
      TextLane{"json", PayloadFormat::Json, expected_json}, TextLane{"xml", PayloadFormat::Xml, expected_xml},
      TextLane{"csv", PayloadFormat::Csv, expected_csv}, TextLane{"text", PayloadFormat::Text, expected_text}};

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

  RegistrySnapshot sample_definitions()
  {
    const FieldDescriptor order{FieldId{0xee000001}, "OrderId", EFieldBase::BASE_UINT64, 8};
    const FieldDescriptor price{FieldId{0xee000002}, "Price", EFieldBase::BASE_FLOAT64, 8};
    FieldDescriptor tag{FieldId{0xee000003}, "Tag", EFieldBase::BASE_CHARS, 4};
    tag._logical._kind = FieldLogicalKind::FixedAscii;
    const FieldDescriptor quantity{FieldId{0xee000004}, "Qty", EFieldBase::BASE_UINT16, 2};
    FieldDescriptor active{FieldId{0xee000005}, "Active", EFieldBase::BASE_BYTE, 1};
    active._logical._kind = FieldLogicalKind::Boolean;
    FieldDescriptor level{FieldId{0xee000006}, "Level", EFieldBase::BASE_BYTES, 3};
    level._logical._kind = FieldLogicalKind::Tuple;
    level._logical._compoundFields = {quantity._id, active._id};
    FieldDescriptor levels{FieldId{0xee000007}, "Levels", EFieldBase::BASE_BYTES, 13};
    levels._logical._kind = FieldLogicalKind::RepeatingGroup;
    levels._logical._compoundFields = {level._id};
    levels._logical._compoundCount = 3;
    RegistrySnapshot snapshot;
    snapshot._fields = {{order, {}}, {price, {}}, {tag, {}}, {quantity, {}}, {active, {}}, {level, {}}, {levels, {}}};
    snapshot._messages = {{MessageDescriptor{sample_schema, "Order", {order._id, price._id, tag._id, levels._id}}, {}}};
    return snapshot;
  }

  std::uint64_t number(std::string_view text)
  {
    std::uint64_t value{};
    const auto end = text.data() + text.size();
    const auto parsed = std::from_chars(text.data(), end, value);
    require(parsed.ec == std::errc{} && parsed.ptr == end, "Expected an unsigned integer");
    return value;
  }

  std::uint64_t fingerprint(std::span<const std::byte> bytes)
  {
    std::uint64_t result = 14695981039346656037ULL;
    for (const auto byte : bytes)
    {
      result ^= std::to_integer<std::uint8_t>(byte);
      result *= 1099511628211ULL;
    }
    return result;
  }

  template<typename Operation>
  auto time_operation(std::uint64_t operations, const Operation& operation)
  {
    for (std::uint64_t index = 0; index < warmups; ++index)
    {
      operation();
    }
    const auto start = Clock::now();
    for (std::uint64_t index = 0; index < operations; ++index)
    {
      operation();
    }
    const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
    require(elapsed > 0, "Clock did not advance");
    return elapsed;
  }

  template<typename Expected, typename Serializer, typename Parser>
  void measure(std::string_view workload, std::span<const PayloadValue> values, const Expected& expected,
               std::uint64_t operations, std::uint64_t rotation, const Serializer& serialize, const Parser& parse)
  {
    const auto original = checked(serialize());
    require(std::ranges::equal(original, expected), "Encoded bytes differ from the independent golden fixture");
    require(std::ranges::equal(checked(parse(original)), values), "Input fixture failed full round trip");
    const auto write = [&]
    {
      require(checked(serialize()).size() == original.size(), "Serialized byte count changed");
    };
    const auto read = [&]
    {
      require(checked(parse(original)).size() == values.size(), "Parsed Field count changed");
    };
    std::chrono::nanoseconds::rep serializeTime{};
    std::chrono::nanoseconds::rep parseTime{};
    if (rotation == 0)
    {
      serializeTime = time_operation(operations, write);
      parseTime = time_operation(operations, read);
    }
    else
    {
      parseTime = time_operation(operations, read);
      serializeTime = time_operation(operations, write);
    }
    const auto final = checked(serialize());
    require(std::ranges::equal(final, expected) && std::ranges::equal(checked(parse(final)), values),
            "Output fixture failed full round trip");
    std::cout << "{\"version\":\"" << detail::framework_version << "\",\"workload\":\"" << workload
              << "\",\"fields\":" << values.size() << ",\"payload_bytes\":" << original.size()
              << ",\"value_bytes\":" << sizeof(PayloadValue)
              << ",\"fingerprint\":" << fingerprint(std::as_bytes(std::span{original}))
              << ",\"operations\":" << operations << ",\"warmups\":" << warmups << ",\"rotation\":" << rotation
              << ",\"elapsed_ns\":{\"serialize\":" << serializeTime << ",\"parse\":" << parseTime << "}}\n";
  }
}

int main(int argc, char** argv)
{
  try
  {
    require(argc == 4, "Usage: angaria_serialization_cost <binary|json|xml|csv|text> <iterations> <rotation>");
    const std::string_view workload = argv[1];
    const auto operations = number(argv[2]);
    const auto rotation = number(argv[3]);
    require(operations != 0 && rotation < 2, "Bad operation count or rotation");
    const auto snapshot = sample_definitions();
    const TupleValue first{{TupleValue{{std::uint16_t{5}, true}}}};
    const TupleValue second{{TupleValue{{std::uint16_t{9}, false}}}};
    const std::array<PayloadValue, 4> values{
        std::uint64_t{42}, 12.5, FixedAsciiValue{"A,&<"}, GroupValue{{first, second}}};
    if (workload == "binary")
    {
      const auto codec = checked(BinaryPayloadCodec::from_snapshot(snapshot, sample_schema, expected_binary.size()));
      measure(workload, values, expected_binary, operations, rotation, [&] { return codec.encode(values); },
              [&](const auto& bytes) { return codec.decode(bytes); });
    }
    else
    {
      const auto lane = std::ranges::find(text_lanes, workload, &TextLane::_name);
      require(lane != text_lanes.end(), "Unknown benchmark workload");
      const auto codec = checked(TextPayloadCodec::from_snapshot(snapshot, sample_schema));
      measure(workload, values, lane->_expected, operations, rotation,
              [&] { return codec.serialize(values, lane->_format); },
              [&](const auto& bytes) { return codec.parse(bytes, lane->_format); });
    }
    return 0;
  }
  catch (const std::exception& error)
  {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
