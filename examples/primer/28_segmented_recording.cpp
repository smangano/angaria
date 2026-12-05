// Record three frames, close the writer, and replay them from a new attachment.
#include "angaria/log.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <filesystem>
#include <iostream>
#include <optional>
#include <utility>
#include <variant>

namespace
{
  using namespace angaria;
  constexpr std::size_t frame_count = 3;
  constexpr std::size_t frame_bytes = 3000;

  Result<std::array<PublicationId, frame_count>> record_frames(const std::filesystem::path& settings)
  {
    auto created = Session::create_from_file(settings, "Recorder");
    if (const auto* error = std::get_if<Error>(&created))
    {
      return *error;
    }
    auto setup = std::get<CreatedSession>(std::move(created));
    auto& producer = setup._creator;
    const auto found = setup._session.registry().find_message("Frame", 1);
    if (const auto* error = std::get_if<Error>(&found))
    {
      return *error;
    }
    MessageHeader header;
    header._schema = std::get<SchemaId>(found);
    header._format = PayloadFormat::OpaqueBytes;
    header._payloadBytes = frame_bytes;
    auto opened = producer.open_writer("Frames");
    if (const auto* error = std::get_if<Error>(&opened))
    {
      return *error;
    }
    auto writer = std::get<QueueWriter>(std::move(opened));

    // Each configured segment has room for one frame of this size.
    // The writer continues through the same Queue when the log grows.
    std::array<PublicationId, frame_count> ids{};
    std::array<std::byte, frame_bytes> payload{};
    for (std::size_t index = 0; index < ids.size(); ++index)
    {
      payload.fill(static_cast<std::byte>(index + 1));
      const auto issued = producer.next_publication_id();
      if (const auto* error = std::get_if<Error>(&issued))
      {
        return *error;
      }
      ids[index] = std::get<PublicationId>(issued);
      const auto sent = writer.send(ids[index], MessageView{header, payload});
      if (const auto* error = std::get_if<Error>(&sent))
      {
        return *error;
      }
      if (std::get<PublicationOutcome>(sent)._status != AcceptanceStatus::Accepted)
      {
        return Error{ErrorCode::InvalidState, "Expected the frame to be accepted", "Frames"};
      }
    }
    const auto capacity = producer.producer_capacity();
    if (const auto* error = std::get_if<Error>(&capacity))
    {
      return *error;
    }
    if (std::get<ProducerCapacity>(capacity)._usedRecords != ids.size())
    {
      return Error{ErrorCode::InvalidState, "Expected three accepted records", "Recorder"};
    }
    return ids;
  }

  OperationResult replay_frames(const std::filesystem::path& settings,
                                const std::array<PublicationId, frame_count>& ids)
  {
    auto attached = Session::attach_from_file(settings);
    if (const auto* error = std::get_if<Error>(&attached))
    {
      return *error;
    }
    auto session = std::get<Session>(std::move(attached));
    auto captured = LogArchive::capture_live(session);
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
    for (std::size_t index = 0; index < ids.size(); ++index)
    {
      const auto next = cursor.read_next();
      if (const auto* error = std::get_if<Error>(&next))
      {
        return *error;
      }
      const auto& record = std::get<std::optional<LogRecord>>(next);
      if (!record || record->_message._header._publication != ids[index] ||
          record->_message._payload.size() != frame_bytes ||
          !std::ranges::all_of(record->_message._payload, [index](std::byte value)
          {
            return value == static_cast<std::byte>(index + 1);
          }))
      {
        return Error{ErrorCode::InvalidState, "Replay did not preserve the frame", "Frames"};
      }
    }
    const auto end = cursor.read_next();
    if (const auto* error = std::get_if<Error>(&end))
    {
      return *error;
    }
    if (std::get<std::optional<LogRecord>>(end))
    {
      return Error{ErrorCode::InvalidState, "Replay returned an unexpected frame", "Frames"};
    }
    std::cout << "The archive replayed three frames after the writer closed.\n";
    return std::monostate{};
  }
}

int main(int argc, char** argv)
{
  if (argc != 2)
  {
    std::cerr << "Usage: angaria_primer_28_segmented_recording SETTINGS.toml\n";
    return 2;
  }
  const auto ids = record_frames(argv[1]);
  if (const auto* error = std::get_if<angaria::Error>(&ids))
  {
    std::cerr << error->_message << '\n';
    return 1;
  }
  const auto replayed = replay_frames(argv[1], std::get<std::array<angaria::PublicationId, frame_count>>(ids));
  if (const auto* error = std::get_if<angaria::Error>(&replayed))
  {
    std::cerr << error->_message << '\n';
    return 1;
  }
  return 0;
}
