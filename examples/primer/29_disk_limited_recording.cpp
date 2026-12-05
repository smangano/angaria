// Reuse one Queue slot while recording twelve frames, then reopen the log.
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
  constexpr std::size_t frame_count = 12;
  constexpr std::size_t frame_bytes = 3000;

  Result<PublicationId> record_and_receive(const std::filesystem::path& settings)
  {
    auto creation = Session::create_from_file(settings, "Recorder");
    if (const auto* error = std::get_if<Error>(&creation))
    {
      return *error;
    }
    auto created = std::get<CreatedSession>(std::move(creation));
    auto& producer = created._creator;
    auto attached = created._session.attach_task("Receiver");
    if (const auto* error = std::get_if<Error>(&attached))
    {
      return *error;
    }
    auto receiver = std::get<Task>(std::move(attached));
    auto writerResult = producer.open_writer("Frames");
    if (const auto* error = std::get_if<Error>(&writerResult))
    {
      return *error;
    }
    auto writer = std::get<QueueWriter>(std::move(writerResult));
    auto sourceResult = receiver.open_source_set("RecordedInput");
    if (const auto* error = std::get_if<Error>(&sourceResult))
    {
      return *error;
    }
    auto source = std::get<SourceQueueSet>(std::move(sourceResult));
    const auto schema = created._session.registry().find_message("Frame", 1);
    if (const auto* error = std::get_if<Error>(&schema))
    {
      return *error;
    }
    MessageHeader header;
    header._schema = std::get<SchemaId>(schema);
    header._format = PayloadFormat::OpaqueBytes;
    header._payloadBytes = frame_bytes;

    PublicationId oldest;
    std::array<std::byte, frame_bytes> payload{};
    for (std::size_t sequence = 1; sequence <= frame_count; ++sequence)
    {
      payload.fill(static_cast<std::byte>(sequence));
      const auto issued = producer.next_publication_id();
      if (const auto* error = std::get_if<Error>(&issued))
      {
        return *error;
      }
      const auto id = std::get<PublicationId>(issued);
      if (sequence == 1)
      {
        oldest = id;
      }
      auto sent = writer.send(id, MessageView{header, payload});
      if (const auto* error = std::get_if<Error>(&sent))
      {
        if (error->_code != ErrorCode::OutcomeUnknown)
        {
          return *error;
        }
        // A send interrupted after commitment keeps its original ID.
        sent = producer.publication_status(id);
        if (const auto* lookupError = std::get_if<Error>(&sent))
        {
          return *lookupError;
        }
      }
      if (std::get<PublicationOutcome>(sent)._status != AcceptanceStatus::Accepted)
      {
        return Error{ErrorCode::InvalidState, "Expected a free Queue slot for the next frame", "Frames"};
      }

      // Taking the frame returns credit for the next send. The borrowed
      // MessageView can be checked here and is dropped before the next receive.
      const auto event = source.receive();
      if (const auto* error = std::get_if<Error>(&event))
      {
        return *error;
      }
      const auto* frame = std::get_if<MessageView>(&event);
      if (!frame || frame->_header._publication != id || frame->_header._queueSequence != sequence ||
          !std::ranges::equal(frame->_payload, payload))
      {
        return Error{ErrorCode::InvalidState, "Expected the frame just sent", "Frames"};
      }
    }

    const auto capacity = producer.producer_capacity();
    if (const auto* error = std::get_if<Error>(&capacity))
    {
      return *error;
    }
    const auto& usage = std::get<ProducerCapacity>(capacity);
    if (!usage._diskLimited || usage._usedRecords != frame_count || !usage._allocatedBytes ||
        *usage._allocatedBytes < frame_count * frame_bytes)
    {
      return Error{ErrorCode::InvalidState, "Expected all twelve frames on disk", "Recorder"};
    }
    const auto historical = producer.publication_status(oldest);
    if (const auto* error = std::get_if<Error>(&historical))
    {
      return *error;
    }
    if (std::get<PublicationOutcome>(historical)._status != AcceptanceStatus::Accepted)
    {
      return Error{ErrorCode::InvalidState, "The first publication outcome is unavailable", "Recorder"};
    }
    const auto closed = source.close();
    if (const auto* error = std::get_if<Error>(&closed))
    {
      return *error;
    }
    std::cout << "Twelve frames passed through one Queue slot and stayed on disk.\n";
    return oldest;
  }

  OperationResult replay_first(const std::filesystem::path& settings, PublicationId oldest)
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
    const auto next = cursor.read_next();
    if (const auto* error = std::get_if<Error>(&next))
    {
      return *error;
    }
    const auto& frame = std::get<std::optional<LogRecord>>(next);
    if (!frame || frame->_message._header._publication != oldest || frame->_message._payload.size() != frame_bytes ||
        !std::ranges::all_of(frame->_message._payload, [](std::byte value) { return value == std::byte{1}; }))
    {
      return Error{ErrorCode::InvalidState, "The archive did not return the first frame", "Frames"};
    }
    std::cout << "After reopening, the archive replayed the first consumed frame.\n";
    return std::monostate{};
  }
}

int main(int argc, char** argv)
{
  if (argc != 2)
  {
    std::cerr << "Usage: angaria_primer_29_disk_limited_recording SETTINGS.toml\n";
    return 2;
  }
  const auto oldest = record_and_receive(argv[1]);
  if (const auto* error = std::get_if<angaria::Error>(&oldest))
  {
    std::cerr << error->_message << '\n';
    return 1;
  }
  const auto replayed = replay_first(argv[1], std::get<angaria::PublicationId>(oldest));
  if (const auto* error = std::get_if<angaria::Error>(&replayed))
  {
    std::cerr << error->_message << '\n';
    return 1;
  }
  return 0;
}
