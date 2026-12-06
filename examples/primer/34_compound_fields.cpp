// Use a fixed array, a tuple, and a bounded history of repeating rows.
#include "angaria/payload.h"
#include "angaria/runtime.h"

#include <cstddef>
#include <cstdint>
#include <iostream>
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
    std::cerr << "Usage: " << argv[0] << " <compound-fields.toml>\n";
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
  const auto schemaResult = registry.find_message("RoomReadings", 1);
  if (const auto* error = std::get_if<Error>(&schemaResult))
  {
    return report(*error);
  }
  auto codecResult = BinaryPayloadCodec::from_registry(registry, std::get<SchemaId>(schemaResult), 64);
  if (const auto* error = std::get_if<Error>(&codecResult))
  {
    return report(*error);
  }
  const auto codec = std::get<BinaryPayloadCodec>(std::move(codecResult));

  const ArrayValue readings{{std::uint16_t{20}, std::uint16_t{21}, std::uint16_t{22}}};
  const TupleValue sensorA{{std::uint8_t{1}, true}};
  const TupleValue sensorB{{std::uint8_t{2}, false}};
  // A history row contains a status tuple and the recorded reading.
  const TupleValue firstRow{{sensorA, std::uint16_t{18}}};
  const TupleValue secondRow{{sensorB, std::uint16_t{19}}};
  std::vector<PayloadValue> values{readings, sensorA, GroupValue{{firstRow, secondRow}}};

  const auto encoded = codec.encode(values);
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
  const auto& roundTrip = std::get<std::vector<PayloadValue>>(decoded);
  if (roundTrip != values)
  {
    std::cerr << "The decoded values differ from the sample.\n";
    return 1;
  }
  const auto& history = std::get<GroupValue>(roundTrip[2]);
  std::cout << "Round-tripped three readings, one status tuple, and " << history._rows.size()
            << " history rows in " << bytes.size() << " Binary bytes.\n";

  values[2] = GroupValue{};
  const auto empty = codec.encode(values);
  if (const auto* error = std::get_if<Error>(&empty))
  {
    return report(*error);
  }
  std::cout << "An empty history group uses " << std::get<std::vector<std::byte>>(empty).size()
            << " Binary bytes for the same message.\n";

  values[2] = GroupValue{{firstRow, secondRow, firstRow, secondRow}};
  const auto oversized = codec.encode(values);
  if (const auto* error = std::get_if<Error>(&oversized))
  {
    if (error->_code != ErrorCode::InvalidArgument)
    {
      return report(*error);
    }
    std::cout << "Four history rows returned InvalidArgument.\n";
    return 0;
  }
  std::cerr << "The codec accepted four history rows.\n";
  return 1;
}
