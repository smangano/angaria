// Load a quote schema and check values before they enter a Binary message.
#include "angaria/payload.h"
#include "angaria/runtime.h"

#include <cstddef>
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

int main(int argc, char** argv)
{
  if (argc != 2)
  {
    std::cerr << "Usage: " << argv[0] << " <field-constraints.toml>\n";
    return 1;
  }

  using namespace angaria;
  auto createResult = Session::create_from_file(argv[1], "Setup");
  if (const auto* error = std::get_if<Error>(&createResult))
  {
    return report(*error);
  }
  auto created = std::get<CreatedSession>(std::move(createResult));
  auto registry = created._session.registry();
  const auto schemaResult = registry.find_message("Quote", 1);
  if (const auto* error = std::get_if<Error>(&schemaResult))
  {
    return report(*error);
  }
  const auto schema = std::get<SchemaId>(schemaResult);
  auto codecResult = BinaryPayloadCodec::from_registry(registry, schema, 14);
  if (const auto* error = std::get_if<Error>(&codecResult))
  {
    return report(*error);
  }
  const auto codec = std::get<BinaryPayloadCodec>(std::move(codecResult));

  // The Flags Field has 16 bits. Import a mask with bit 0 set, then set bit 7.
  constexpr std::size_t flagWidth = 16;
  const auto flagsResult = BitFieldValue::from_hex("0x0001", flagWidth);
  if (const auto* error = std::get_if<Error>(&flagsResult))
  {
    return report(*error);
  }
  auto flags = std::get<BitFieldValue>(flagsResult);
  const auto setResult = flags.set(7, flagWidth);
  if (const auto* error = std::get_if<Error>(&setResult))
  {
    return report(*error);
  }
  const auto flagsText = flags.to_hex(flagWidth);
  if (const auto* error = std::get_if<Error>(&flagsText))
  {
    return report(*error);
  }
  std::cout << "Built the 16-bit flags mask " << std::get<std::string>(flagsText) << ".\n";

  const std::vector<PayloadValue> quote{std::int64_t{125}, FixedAsciiValue{"BOND"}, flags};
  const auto encoded = codec.encode(quote);
  if (const auto* error = std::get_if<Error>(&encoded))
  {
    return report(*error);
  }
  const auto& bytes = std::get<std::vector<std::byte>>(encoded);
  const auto decoded = codec.decode(bytes);
  if (const auto* error = std::get_if<Error>(&decoded))
  {
    return report(*error);
  }
  if (std::get<std::vector<PayloadValue>>(decoded) != quote)
  {
    std::cerr << "The decoded quote differs from the input.\n";
    return 1;
  }
  std::cout << "Round-tripped BOND at 125 ticks in " << bytes.size() << " Binary bytes.\n";

  // Both values below have the expected C++ type and byte width. The Field
  // constraints reject the values themselves.
  const auto highPrice = codec.encode({std::int64_t{1000}, FixedAsciiValue{"BOND"}, flags});
  if (const auto* error = std::get_if<Error>(&highPrice))
  {
    if (error->_code != ErrorCode::InvalidArgument)
    {
      return report(*error);
    }
    std::cout << "An out-of-range price returned InvalidArgument.\n";
  }
  else
  {
    std::cerr << "The codec accepted a price above 999 ticks.\n";
    return 1;
  }

  const auto lowercaseCode = codec.encode({std::int64_t{125}, FixedAsciiValue{"bond"}, flags});
  if (const auto* error = std::get_if<Error>(&lowercaseCode))
  {
    if (error->_code != ErrorCode::InvalidArgument)
    {
      return report(*error);
    }
    std::cout << "A lowercase quote code returned InvalidArgument.\n";
    return 0;
  }
  std::cerr << "The codec accepted a lowercase quote code.\n";
  return 1;
}
