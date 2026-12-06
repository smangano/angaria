// Send two pre-encoded messages and verify that their labels and bytes survive replay.
#include "angaria/log.h"
#include "angaria/runtime.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <filesystem>
#include <iostream>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <variant>

namespace
{
  using namespace angaria;

  // FIX TagValue separates its text fields with the byte 0x01 (octal 001).
  constexpr std::string_view fix_heartbeat =
      "8=FIX.4.4\001" "9=51\001" "35=0\001" "49=DEMO\001" "56=TEST\001"
      "34=1\001" "52=20261206-00:00:00.000\001" "10=026\001";

  // This SBE application uses an eight-byte header and one little-endian uint32 value, 42.
  constexpr std::array sbe_sample{
      std::byte{4}, std::byte{0}, std::byte{1}, std::byte{0},
      std::byte{1}, std::byte{0}, std::byte{0}, std::byte{0},
      std::byte{42}, std::byte{0}, std::byte{0}, std::byte{0}};

  struct Frame
  {
    std::string_view _schemaName;
    std::string_view _label;
    PayloadFormat _format;
    std::span<const std::byte> _bytes;
  };

  Result<MessageHeader> exchange_frame(Task& feed, QueueWriter& writer, SourceQueueSet& source, const Frame& frame)
  {
    const auto selected = feed.registry().find_message(frame._schemaName, 1);
    if (const auto* error = std::get_if<Error>(&selected))
    {
      return *error;
    }
    const auto schema = std::get<SchemaId>(selected);
    const auto definition = feed.registry().describe_message(schema);
    if (const auto* error = std::get_if<Error>(&definition))
    {
      return *error;
    }
    const auto format = std::get<MessageDescriptor>(definition).payload_format();
    if (format != frame._format)
    {
      return Error{ErrorCode::InvalidArgument, "The schema label differs from the supplied encoding", "Frames"};
    }

    const auto issued = feed.next_publication_id();
    if (const auto* error = std::get_if<Error>(&issued))
    {
      return *error;
    }
    const auto id = std::get<PublicationId>(issued);
    MessageHeader header;
    header._schema = schema;
    header._format = format;
    header._payloadBytes = frame._bytes.size();
    const auto sent = writer.send(id, MessageView{header, frame._bytes});
    if (const auto* error = std::get_if<Error>(&sent))
    {
      return *error;
    }
    if (std::get<PublicationOutcome>(sent)._status != AcceptanceStatus::Accepted)
    {
      return Error{ErrorCode::InvalidState, "The Queue did not accept the frame", "Frames"};
    }

    const auto received = source.receive();
    if (const auto* error = std::get_if<Error>(&received))
    {
      return *error;
    }
    // Use the payload here, while the view still borrows the Source's slot.
    const auto* message = std::get_if<MessageView>(&received);
    if (!message || message->_header._publication != id || message->_header._schema != schema ||
        message->_header._format != format || message->_header._payloadBytes != frame._bytes.size() ||
        !std::ranges::equal(message->_payload, frame._bytes))
    {
      return Error{ErrorCode::InvalidState, "The received frame differs from the submitted bytes", "ConsumerInput"};
    }
    std::cout << "Received " << frame._label << " (" << message->_header._payloadBytes << " bytes).\n";
    return message->_header;
  }

  OperationResult run_lesson(const std::filesystem::path& settings)
  {
    auto creation = Session::create_from_file(settings, "Feed");
    if (const auto* error = std::get_if<Error>(&creation))
    {
      return *error;
    }
    auto created = std::get<CreatedSession>(std::move(creation));
    auto opened_writer = created._creator.open_writer("Frames");
    if (const auto* error = std::get_if<Error>(&opened_writer))
    {
      return *error;
    }
    auto writer = std::get<QueueWriter>(std::move(opened_writer));
    auto attached = created._session.attach_task("Consumer");
    if (const auto* error = std::get_if<Error>(&attached))
    {
      return *error;
    }
    auto consumer = std::get<Task>(std::move(attached));
    auto opened_source = consumer.open_source_set("ConsumerInput");
    if (const auto* error = std::get_if<Error>(&opened_source))
    {
      return *error;
    }
    auto source = std::get<SourceQueueSet>(std::move(opened_source));

    const std::array frames{
        Frame{"Heartbeat", "FIX TagValue", PayloadFormat::FixTagValue,
              std::as_bytes(std::span{fix_heartbeat.data(), fix_heartbeat.size()})},
        Frame{"Sample", "SBE", PayloadFormat::Sbe, sbe_sample}};
    std::array<MessageHeader, 2> headers;
    for (std::size_t index = 0; index < frames.size(); ++index)
    {
      const auto received = exchange_frame(created._creator, writer, source, frames[index]);
      if (const auto* error = std::get_if<Error>(&received))
      {
        return *error;
      }
      headers[index] = std::get<MessageHeader>(received);
    }
    const auto closed = source.close();
    if (const auto* error = std::get_if<Error>(&closed))
    {
      return *error;
    }

    auto captured = LogArchive::capture_live(created._session);
    if (const auto* error = std::get_if<Error>(&captured))
    {
      return *error;
    }
    auto archive = std::get<LogArchive>(std::move(captured));
    auto publications = archive.publications();
    if (const auto* error = std::get_if<Error>(&publications))
    {
      return *error;
    }
    auto cursor = std::get<LogCursor>(std::move(publications));
    for (std::size_t index = 0; index < frames.size(); ++index)
    {
      const auto next = cursor.read_next();
      if (const auto* error = std::get_if<Error>(&next))
      {
        return *error;
      }
      const auto& record = std::get<std::optional<LogRecord>>(next);
      const auto& expected = headers[index];
      if (!record || record->_message._header._publication != expected._publication ||
          record->_message._header._schema != expected._schema || record->_message._header._format != expected._format ||
          record->_message._header._payloadBytes != expected._payloadBytes ||
          !std::ranges::equal(record->_message._payload, frames[index]._bytes))
      {
        return Error{ErrorCode::InvalidState, "Replay differs from the submitted frame", "archive"};
      }
    }
    if (archive.publication_count() != frames.size())
    {
      return Error{ErrorCode::InvalidState, "Expected one archive record for each frame", "archive"};
    }
    std::cout << "Replay preserved both payload labels, lengths, and bytes.\n";
    return std::monostate{};
  }
}

int main(int argc, char** argv)
{
  if (argc != 2)
  {
    std::cerr << "Usage: angaria_primer_32_labeled_payloads SETTINGS.toml\n";
    return 2;
  }
  const auto result = run_lesson(argv[1]);
  if (const auto* error = std::get_if<angaria::Error>(&result))
  {
    std::cerr << error->_message << '\n';
    return 1;
  }
  return 0;
}
