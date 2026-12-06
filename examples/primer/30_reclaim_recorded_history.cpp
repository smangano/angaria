// Reclaim two consumed frames, then receive and replay from the retained range.
#include "angaria/log.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <optional>
#include <utility>
#include <variant>

namespace
{
  using namespace angaria;

  constexpr std::size_t frame_bytes = 3000;
  constexpr std::size_t frame_count = 4;
  constexpr std::uint64_t reclaim_through = 2;

  Result<std::array<PublicationId, frame_count>> record_frames(Task& producer, QueueWriter& writer,
                                                             SourceQueueSet& source, SchemaId schema)
  {
    std::array<PublicationId, frame_count> recorded;
    std::array<std::byte, frame_bytes> payload{};
    MessageHeader header;
    header._schema = schema;
    header._format = PayloadFormat::OpaqueBytes;
    header._payloadBytes = payload.size();
    for (std::size_t index = 0; index < recorded.size(); ++index)
    {
      const auto sequence = index + 1;
      payload.fill(static_cast<std::byte>(sequence));
      const auto issued = producer.next_publication_id();
      if (const auto* error = std::get_if<Error>(&issued))
      {
        return *error;
      }
      const auto id = std::get<PublicationId>(issued);
      const auto sent = writer.send(id, MessageView{header, payload});
      if (const auto* error = std::get_if<Error>(&sent))
      {
        return *error;
      }
      if (std::get<PublicationOutcome>(sent)._status != AcceptanceStatus::Accepted)
      {
        return Error{ErrorCode::InvalidState, "Expected the send to be accepted", "Frames"};
      }
      const auto received = source.receive();
      if (const auto* error = std::get_if<Error>(&received))
      {
        return *error;
      }
      const auto* frame = std::get_if<MessageView>(&received);
      if (!frame || frame->_header._queueSequence != sequence || frame->_header._publication != id ||
          !std::ranges::equal(frame->_payload, payload))
      {
        return Error{ErrorCode::InvalidState, "Expected the frame just sent", "RecordedInput"};
      }
      recorded[index] = id;
    }
    return recorded;
  }

  OperationResult check_retained(Session& session, Task& consumer, PublicationId expected)
  {
    auto opened = consumer.open_source_set("RecordedInput");
    if (const auto* error = std::get_if<Error>(&opened))
    {
      return *error;
    }
    auto replacement = std::get<SourceQueueSet>(std::move(opened));
    const auto received = replacement.receive();
    if (const auto* error = std::get_if<Error>(&received))
    {
      return *error;
    }
    const auto* frame = std::get_if<MessageView>(&received);
    if (!frame || frame->_header._queueSequence != reclaim_through + 1 ||
        frame->_header._publication != expected)
    {
      return Error{ErrorCode::InvalidState, "Expected the Source to reopen at frame 3", "RecordedInput"};
    }
    const auto closed = replacement.close();
    if (const auto* error = std::get_if<Error>(&closed))
    {
      return *error;
    }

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
    const auto& record = std::get<std::optional<LogRecord>>(next);
    if (archive.publication_count() != frame_count - reclaim_through || !record ||
        record->_message._header._publication != expected || record->_message._payload.size() != frame_bytes ||
        record->_message._payload.front() != std::byte{3})
    {
      return Error{ErrorCode::InvalidState, "Expected the archive to start at frame 3", "archive"};
    }
    std::cout << "The reopened Source and the new archive both start at frame 3.\n";
    return std::monostate{};
  }

  OperationResult reclaim_history(const std::filesystem::path& settings)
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
    auto consumer = std::get<Task>(std::move(attached));
    auto writerResult = producer.open_writer("Frames");
    if (const auto* error = std::get_if<Error>(&writerResult))
    {
      return *error;
    }
    auto writer = std::get<QueueWriter>(std::move(writerResult));
    auto sourceResult = consumer.open_source_set("RecordedInput");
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
    const auto sent = record_frames(producer, writer, source, std::get<SchemaId>(schema));
    if (const auto* error = std::get_if<Error>(&sent))
    {
      return *error;
    }
    const auto& ids = std::get<std::array<PublicationId, frame_count>>(sent);

    const auto live = writer.reclaim_recorded_prefix(reclaim_through);
    const auto* liveError = std::get_if<Error>(&live);
    if (!liveError || liveError->_code != ErrorCode::OwnershipBusy)
    {
      return Error{ErrorCode::InvalidState, "Expected the live Source to protect its history", "Frames"};
    }
    const auto closed = source.close();
    if (const auto* error = std::get_if<Error>(&closed))
    {
      return *error;
    }

    const auto retained = writer.recorded_retained_range();
    if (const auto* error = std::get_if<Error>(&retained))
    {
      return *error;
    }
    const auto& initialRange = std::get<RecordedRetainedRange>(retained);
    if (initialRange._firstPublication != ids.front() || initialRange._lastPublication != ids.back())
    {
      return Error{ErrorCode::InvalidState, "Expected the complete recorded range", "Frames"};
    }

    {
      // A frozen archive keeps its original history until it goes out of scope.
      const auto archive = LogArchive::capture_live(created._session);
      if (const auto* error = std::get_if<Error>(&archive))
      {
        return *error;
      }
      const auto pinned = writer.reclaim_recorded_prefix(reclaim_through);
      const auto* error = std::get_if<Error>(&pinned);
      if (!error || error->_code != ErrorCode::OwnershipBusy)
      {
        return Error{ErrorCode::InvalidState, "Expected the archive to protect its history", "Frames"};
      }
    }
    std::cout << "The open Source and frozen archive each returned OwnershipBusy when reclaiming.\n";

    const auto reclaimed = writer.reclaim_recorded_prefix(reclaim_through);
    if (const auto* error = std::get_if<Error>(&reclaimed))
    {
      return *error;
    }
    const auto& report = std::get<RecordedReclamation>(reclaimed);
    if (report._reclaimedBytes == 0 || report._retained._firstQueueSequence != reclaim_through + 1 ||
        report._retained._lastQueueSequence != frame_count || !report._retained._hasExpiredHistory)
    {
      return Error{ErrorCode::InvalidState, "Expected to reclaim frames 1 and 2", "Frames"};
    }
    const auto expired = producer.publication_status(ids.front());
    const auto* expiredError = std::get_if<Error>(&expired);
    if (!expiredError || expiredError->_code != ErrorCode::HistoryUnavailable)
    {
      return Error{ErrorCode::InvalidState, "Expected frame 1 to have expired", "Frames"};
    }
    std::cout << "Reclaimed frames 1 and 2. The oldest publication now returns HistoryUnavailable.\n";
    return check_retained(created._session, consumer, ids[reclaim_through]);
  }
}

int main(int argc, char** argv)
{
  if (argc != 2)
  {
    std::cerr << "Usage: angaria_primer_30_reclaim_recorded_history SETTINGS.toml\n";
    return 2;
  }
  const auto result = reclaim_history(argv[1]);
  if (const auto* error = std::get_if<angaria::Error>(&result))
  {
    std::cerr << error->_message << '\n';
    return 1;
  }
  return 0;
}
