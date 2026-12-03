// Send two lengths with one schema, then verify the live and recorded bytes.
#include "angaria/log.h"
#include "angaria/runtime.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <filesystem>
#include <iostream>
#include <optional>
#include <span>
#include <utility>
#include <variant>

namespace
{
  using namespace angaria;

  Result<PublicationOutcome> send_frame(Task& feed, QueueWriter& writer, SchemaId schema,
                                         std::span<const std::byte> bytes)
  {
    auto issued = feed.next_publication_id();
    if (const auto* error = std::get_if<Error>(&issued))
    {
      return *error;
    }
    const auto id = std::get<PublicationId>(issued);

    // The schema supplies the maximum. The header supplies this message's size.
    MessageHeader header;
    header._schema = schema;
    header._format = PayloadFormat::OpaqueBytes;
    header._payloadBytes = bytes.size();
    auto sent = writer.send(id, MessageView{header, bytes});
    if (const auto* error = std::get_if<Error>(&sent); error && error->_code == ErrorCode::OutcomeUnknown)
    {
      return feed.publication_status(id);
    }
    return sent;
  }

  OperationResult run_lesson(const std::filesystem::path& configuration)
  {
    auto creation = Session::create_from_file(configuration, "Feed");
    if (const auto* error = std::get_if<Error>(&creation))
    {
      return *error;
    }
    auto created = std::get<CreatedSession>(std::move(creation));
    auto selected = created._session.registry().find_message("Frame", 1);
    if (const auto* error = std::get_if<Error>(&selected))
    {
      return *error;
    }
    const auto schema = std::get<SchemaId>(selected);
    auto opened_writer = created._creator.open_writer("Frames");
    if (const auto* error = std::get_if<Error>(&opened_writer))
    {
      return *error;
    }
    auto writer = std::get<QueueWriter>(std::move(opened_writer));

    const std::array short_frame{std::byte{0}, std::byte{0xff}, std::byte{0x41}};
    const std::array<std::byte, 8> full_frame{std::byte{0x7f}, std::byte{0x80}};
    const std::array<std::span<const std::byte>, 2> frames{short_frame, full_frame};
    for (const auto frame : frames)
    {
      auto sent = send_frame(created._creator, writer, schema, frame);
      if (const auto* error = std::get_if<Error>(&sent))
      {
        return *error;
      }
      if (std::get<PublicationOutcome>(sent)._status != AcceptanceStatus::Accepted)
      {
        return Error{ErrorCode::InvalidState, "Expected the Queue to accept the frame", "Frames"};
      }
    }

    // The Queue is already full. The schema limit is checked before credit.
    const std::array<std::byte, 9> too_large{};
    const auto rejected = send_frame(created._creator, writer, schema, too_large);
    const auto* error = std::get_if<Error>(&rejected);
    if (!error)
    {
      return Error{ErrorCode::InvalidState, "Expected the nine-byte frame to fail", "Frames"};
    }
    if (error->_code != ErrorCode::PayloadTooLarge)
    {
      return *error;
    }
    std::cout << "Rejected 9 bytes with PayloadTooLarge.\n";

    auto attached = created._session.attach_task("Consumer");
    if (const auto* attach_error = std::get_if<Error>(&attached))
    {
      return *attach_error;
    }
    auto consumer = std::get<Task>(std::move(attached));
    auto opened_source = consumer.open_source_set("ConsumerInputs");
    if (const auto* open_error = std::get_if<Error>(&opened_source))
    {
      return *open_error;
    }
    auto source = std::get<SourceQueueSet>(std::move(opened_source));
    auto received = source.receive();
    if (const auto* receive_error = std::get_if<Error>(&received))
    {
      return *receive_error;
    }
    const auto* short_view = std::get_if<MessageView>(&received);
    if (!short_view)
    {
      return Error{ErrorCode::InvalidState, "Expected the first frame", "ConsumerInputs"};
    }
    // Copy while this borrow is still valid. The next receive ends the borrow.
    auto copied = short_view->copy_message(8);
    if (const auto* copy_error = std::get_if<Error>(&copied))
    {
      return *copy_error;
    }
    auto following = source.receive();
    if (const auto* receive_error = std::get_if<Error>(&following))
    {
      return *receive_error;
    }
    const auto* full_view = std::get_if<MessageView>(&following);
    const auto& owned = std::get<Message>(copied);
    if (!full_view || !std::ranges::equal(full_view->_payload, full_frame) ||
        !std::ranges::equal(owned._payload, short_frame))
    {
      return Error{ErrorCode::InvalidState, "The live frames differ from the original bytes", "ConsumerInputs"};
    }
    std::cout << "Received 3 and 8 bytes. The owning copy still has " << owned._payload.size() << " bytes.\n";

    auto captured = LogArchive::capture_live(created._session);
    if (const auto* capture_error = std::get_if<Error>(&captured))
    {
      return *capture_error;
    }
    auto archive = std::get<LogArchive>(std::move(captured));
    auto publications = archive.publications();
    if (const auto* cursor_error = std::get_if<Error>(&publications))
    {
      return *cursor_error;
    }
    auto cursor = std::get<LogCursor>(std::move(publications));
    for (const auto frame : frames)
    {
      auto next = cursor.read_next();
      if (const auto* replay_error = std::get_if<Error>(&next))
      {
        return *replay_error;
      }
      const auto& record = std::get<std::optional<LogRecord>>(next);
      if (!record || record->_message._header._format != PayloadFormat::OpaqueBytes ||
          !std::ranges::equal(record->_message._payload, frame))
      {
        return Error{ErrorCode::InvalidState, "Replay differs from the original frame", "Frames"};
      }
    }
    if (archive.publication_count() != frames.size())
    {
      return Error{ErrorCode::InvalidState, "Only the two accepted frames should be recorded", "Frames"};
    }
    std::cout << "Replayed the exact 3-byte and 8-byte frames.\n";
    return std::monostate{};
  }
}

int main(int argc, char** argv)
{
  if (argc != 2)
  {
    std::cerr << "Usage: " << argv[0] << " CONFIGURATION.toml\n";
    return 1;
  }
  const auto result = run_lesson(argv[1]);
  if (const auto* error = std::get_if<angaria::Error>(&result))
  {
    std::cerr << error->_path << ": " << error->_message << '\n';
    return 1;
  }
}
