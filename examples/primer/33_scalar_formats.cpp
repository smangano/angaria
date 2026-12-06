// Encode one monitoring sample using the exact schema declared in TOML.
#include "angaria/payload.h"
#include "angaria/runtime.h"

#include <chrono>
#include <cstddef>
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
    std::cerr << "Usage: " << argv[0] << " <scalar-formats.toml>\n";
    return 1;
  }

  using namespace angaria;
  using namespace std::chrono;

  auto createResult = Session::create_from_file(argv[1], "Setup");
  if (const auto* error = std::get_if<Error>(&createResult))
  {
    return report(*error);
  }
  auto created = std::get<CreatedSession>(std::move(createResult));
  auto registry = created._session.registry();
  const auto schemaResult = registry.find_message("MonitoringSample", 1);
  if (const auto* error = std::get_if<Error>(&schemaResult))
  {
    return report(*error);
  }
  const auto schema = std::get<SchemaId>(schemaResult);
  constexpr std::uint64_t payloadLimit = 128;
  auto codecResult = BinaryPayloadCodec::from_registry(registry, schema, payloadLimit);
  if (const auto* error = std::get_if<Error>(&codecResult))
  {
    return report(*error);
  }
  const auto codec = std::get<BinaryPayloadCodec>(std::move(codecResult));

  // In a mask, byte zero contains bits 0 through 7. The high bit of
  // the last byte is bit 127 or 255, depending on the registered width.
  BitField128Value channels;
  channels._bytes.front() = std::byte{0x01};
  channels._bytes.back() = std::byte{0x80};
  BitField256Value alarms;
  alarms._bytes.back() = std::byte{0x80};
  const GuidValue instrument{{std::byte{0x00}, std::byte{0x11}, std::byte{0x22}, std::byte{0x33},
                             std::byte{0x44}, std::byte{0x55}, std::byte{0x46}, std::byte{0x77},
                             std::byte{0x88}, std::byte{0x99}, std::byte{0xaa}, std::byte{0xbb},
                             std::byte{0xcc}, std::byte{0xdd}, std::byte{0xee}, std::byte{0xff}}};
  const auto leapDay = year{2024}/February/day{29};
  const TimeValue localTime{hours{13} + minutes{15}, hours{5} + minutes{30}};
  const TimeValue utcTime{hours{7} + minutes{45}};
  std::vector<PayloadValue> values{channels, alarms, DateValue{leapDay}, localTime,
                                   DateTimeValue{leapDay, utcTime},
                                   TimestampValue{UtcTimestamp{sys_days{leapDay}} + utcTime._sinceMidnight},
                                   DurationValue{-27, DurationUnit::Microseconds}, SequenceValue{42}, instrument};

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

  const auto& clock = std::get<TimeValue>(roundTrip[3]);
  std::cout << "Round-tripped " << roundTrip.size() << " Fields in " << bytes.size() << " Binary bytes.\n"
            << "Local clock counts " << duration_cast<minutes>(clock._sinceMidnight).count()
            << " minutes since midnight, with UTC offset +" << duration_cast<minutes>(clock._utcOffset).count()
            << " minutes.\n"
            << "Sequence is " << std::get<SequenceValue>(roundTrip[7])._value << ".\n";

  values[2] = DateValue{year{2024}/February/day{30}};
  const auto invalidDate = codec.encode(values);
  if (const auto* error = std::get_if<Error>(&invalidDate))
  {
    if (error->_code != ErrorCode::InvalidArgument)
    {
      return report(*error);
    }
    std::cout << "February 30 returned InvalidArgument.\n";
    return 0;
  }
  std::cerr << "The invalid calendar date was accepted.\n";
  return 1;
}
