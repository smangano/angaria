// Convert one schema-defined message to four text formats and back.
#include "angaria/serialization.h"

#include <array>
#include <cstdint>
#include <iostream>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace
{
  int report(const angaria::Error& error)
  {
    std::cerr << "Angaria error at " << error._path << " (" << error._message << ")\n";
    return 1;
  }
}

int main()
{
  using namespace angaria;
  constexpr FieldId sensor{0xee000070};
  constexpr FieldId reading{0xee000071};
  constexpr FieldId readings{0xee000072};
  constexpr SchemaId schema{MessageType{1}, 1};

  // A local Registry snapshot supplies the two message Fields and the
  // reusable definition for each element of the readings array.
  FieldLogicalMetadata array{FieldLogicalKind::Array};
  array._compoundFields = {reading};
  array._compoundCount = 3;
  RegistrySnapshot snapshot;
  snapshot._fields = {
      {{sensor, "Sensor", EFieldBase::BASE_CHARS, 4, {}, {FieldLogicalKind::FixedAscii}}, {}},
      {{reading, "Reading", EFieldBase::BASE_UINT16, 2}, {}},
      {{readings, "Readings", EFieldBase::BASE_BYTES, 6, {}, std::move(array)}, {}}};
  snapshot._messages = {{{schema, "SensorReport", {sensor, readings}}, {}}};

  const auto codecResult = TextPayloadCodec::from_snapshot(snapshot, schema, {1024, 16});
  if (const auto* error = std::get_if<Error>(&codecResult))
  {
    return report(*error);
  }
  const auto& codec = std::get<TextPayloadCodec>(codecResult);
  const std::vector<PayloadValue> values{
      FixedAsciiValue{"R<&1"}, ArrayValue{{std::uint16_t{20}, std::uint16_t{21}, std::uint16_t{22}}}};
  const std::array formats{std::pair{PayloadFormat::Json, "JSON"}, std::pair{PayloadFormat::Xml, "XML"},
                           std::pair{PayloadFormat::Csv, "CSV"}, std::pair{PayloadFormat::Text, "text"}};
  for (const auto& [format, name] : formats)
  {
    const auto encoded = codec.serialize(values, format);
    if (const auto* error = std::get_if<Error>(&encoded))
    {
      return report(*error);
    }
    const auto& bytes = std::get<std::string>(encoded);
    const auto decoded = codec.parse(bytes, format);
    if (const auto* error = std::get_if<Error>(&decoded))
    {
      return report(*error);
    }
    if (std::get<std::vector<PayloadValue>>(decoded) != values)
    {
      std::cerr << "The decoded " << name << " values differ from the sample.\n";
      return 1;
    }
    if (format == PayloadFormat::Json)
    {
      std::cout << "JSON " << bytes << '\n';
    }
    std::cout << "Round-tripped " << name << ".\n";
  }

  const auto shortArray = codec.parse(R"(["R<&1",[20,21]])", PayloadFormat::Json);
  if (const auto* error = std::get_if<Error>(&shortArray))
  {
    if (error->_code != ErrorCode::InvalidArgument)
    {
      return report(*error);
    }
    std::cout << "A short array returned InvalidArgument.\n";
    return 0;
  }
  std::cerr << "The codec accepted an array with only two readings.\n";
  return 1;
}
