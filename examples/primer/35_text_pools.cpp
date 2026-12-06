// Share UTF-8 text between producers and readers in one Session.
#include "angaria/payload.h"
#include "angaria/runtime.h"
#include "angaria/text_pools.h"

#include <cstddef>
#include <iostream>
#include <string>
#include <string_view>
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
    std::cerr << "Usage: " << argv[0] << " <text-pools.toml>\n";
    return 1;
  }

  using namespace angaria;
  auto createResult = Session::create_from_file(argv[1], "Setup");
  if (const auto* error = std::get_if<Error>(&createResult))
  {
    return report(*error);
  }
  auto created = std::get<CreatedSession>(std::move(createResult));
  auto poolResult = created._session.text_pools();
  if (const auto* error = std::get_if<Error>(&poolResult))
  {
    return report(*error);
  }
  auto pools = std::get<TextPools>(std::move(poolResult));

  const std::string_view label = "caf\xc3\xa9";
  const std::string_view description = "Ready \xe2\x9c\x93";
  // Interning adds text to the Session once, so a codec can look up its reference.
  const auto symbol = pools.intern_symbol(label);
  if (const auto* error = std::get_if<Error>(&symbol))
  {
    return report(*error);
  }
  const auto string = pools.intern_string(description);
  if (const auto* error = std::get_if<Error>(&string))
  {
    return report(*error);
  }

  const auto repeated = pools.intern_symbol(label);
  if (const auto* error = std::get_if<Error>(&repeated))
  {
    return report(*error);
  }
  if (std::get<SymbolReference>(repeated) != std::get<SymbolReference>(symbol))
  {
    std::cerr << "The same text received a different Symbol reference.\n";
    return 1;
  }
  std::cout << "Repeating the symbol reused its reference.\n";

  auto registry = created._session.registry();
  const auto schemaResult = registry.find_message("Status", 1);
  if (const auto* error = std::get_if<Error>(&schemaResult))
  {
    return report(*error);
  }
  const auto schema = std::get<SchemaId>(schemaResult);
  auto writerCodecResult = BinaryPayloadCodec::from_registry(registry, schema, 12);
  if (const auto* error = std::get_if<Error>(&writerCodecResult))
  {
    return report(*error);
  }
  const auto writerCodec = std::get<BinaryPayloadCodec>(std::move(writerCodecResult));
  const std::vector<PayloadValue> values{SymbolValue{std::string(label)}, Utf8StringValue{std::string(description)}};
  const auto encoded = writerCodec.encode(values);
  if (const auto* error = std::get_if<Error>(&encoded))
  {
    return report(*error);
  }
  const auto& bytes = std::get<std::vector<std::byte>>(encoded);

  // A reader can open the same Session independently and resolve these references.
  auto attachResult = Session::attach_from_file(argv[1]);
  if (const auto* error = std::get_if<Error>(&attachResult))
  {
    return report(*error);
  }
  auto reader = std::get<Session>(std::move(attachResult));
  auto readerCodecResult = BinaryPayloadCodec::from_registry(reader.registry(), schema, 12);
  if (const auto* error = std::get_if<Error>(&readerCodecResult))
  {
    return report(*error);
  }
  const auto readerCodec = std::get<BinaryPayloadCodec>(std::move(readerCodecResult));
  const auto decoded = readerCodec.decode(bytes);
  if (const auto* error = std::get_if<Error>(&decoded))
  {
    return report(*error);
  }
  if (std::get<std::vector<PayloadValue>>(decoded) != values)
  {
    std::cerr << "The decoded text differs from the sample.\n";
    return 1;
  }
  std::cout << "Round-tripped pooled UTF-8 text in " << bytes.size() << " Binary bytes after attachment.\n";

  const auto overflow = pools.intern_symbol("tea");
  if (const auto* error = std::get_if<Error>(&overflow))
  {
    if (error->_code != ErrorCode::CapacityExceeded)
    {
      return report(*error);
    }
    std::cout << "A second distinct symbol returned CapacityExceeded.\n";
    return 0;
  }
  std::cerr << "The pool accepted a second distinct symbol.\n";
  return 1;
}
