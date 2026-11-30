// A two-message freshness window skips stale delivery while retaining every
// accepted message for replay. This lesson also works with acknowledgment=none.
#include "angaria/log.h"
#include "angaria/payload.h"
#include "angaria/runtime.h"

#include <chrono>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <iostream>
#include <utility>
#include <variant>
#include <vector>

namespace
{
  using namespace angaria;

  OperationResult run_lesson(const std::filesystem::path& configuration)
  {
    auto creation = Session::create_from_file(configuration, "Feed");
    if (const auto* error = std::get_if<Error>(&creation))
    {
      return *error;
    }
    auto created = std::get<CreatedSession>(std::move(creation));
    auto registry = created._session.registry();
    auto schemaResult = registry.find_message("Tick", 1);
    if (const auto* error = std::get_if<Error>(&schemaResult))
    {
      return *error;
    }
    const auto schema = std::get<SchemaId>(schemaResult);
    auto codecResult = BinaryPayloadCodec::from_registry(registry, schema, 8);
    if (const auto* error = std::get_if<Error>(&codecResult))
    {
      return *error;
    }
    const auto codec = std::get<BinaryPayloadCodec>(std::move(codecResult));
    auto writerResult = created._creator.open_writer("Ticks");
    if (const auto* error = std::get_if<Error>(&writerResult))
    {
      return *error;
    }
    auto writer = std::get<QueueWriter>(std::move(writerResult));
    for (std::int64_t sequence = 1; sequence <= 6; ++sequence)
    {
      auto encoded = codec.encode({100 + sequence});
      if (const auto* error = std::get_if<Error>(&encoded))
      {
        return *error;
      }
      const auto bytes = std::get<std::vector<std::byte>>(std::move(encoded));
      auto issued = created._creator.next_publication_id();
      if (const auto* error = std::get_if<Error>(&issued))
      {
        return *error;
      }
      MessageHeader header;
      header._schema = schema;
      header._payloadBytes = bytes.size();
      auto sending = writer.send(std::get<PublicationId>(issued), MessageView{header, bytes});
      if (const auto* error = std::get_if<Error>(&sending))
      {
        // Stop on an uncertain result. A real application must resolve this
        // same publication ID before deciding whether to retry or advance.
        return *error;
      }
      if (std::get<PublicationOutcome>(sending)._status != AcceptanceStatus::Accepted)
      {
        return Error{ErrorCode::InvalidState, "Expected six recorded publications", "lesson.send"};
      }
    }
    std::cout << "Accepted 6 messages with a delivery window of 2.\n";
    auto attachment = created._session.attach_task("Consumer");
    if (const auto* error = std::get_if<Error>(&attachment))
    {
      return *error;
    }
    auto consumer = std::get<Task>(std::move(attachment));
    auto opening = consumer.open_source_set("ConsumerInputs");
    if (const auto* error = std::get_if<Error>(&opening))
    {
      return *error;
    }
    auto source = std::get<SourceQueueSet>(std::move(opening));
    auto event = source.receive(std::chrono::seconds{1});
    if (const auto* error = std::get_if<Error>(&event))
    {
      return *error;
    }
    const auto* gap = std::get_if<DeliveryGap>(&event);
    if (!gap || gap->_queue != writer.id() || gap->_firstSequence != 1 || gap->_lastSequence != 4)
    {
      return Error{ErrorCode::InvalidState, "Expected an explicit gap for sequences 1..4", "lesson.gap"};
    }
    std::cout << "Gap: Queue sequences 1..4.\n";
    auto closing = source.close();
    if (const auto* error = std::get_if<Error>(&closing))
    {
      return *error;
    }
    auto reopening = consumer.open_source_set("ConsumerInputs");
    if (const auto* error = std::get_if<Error>(&reopening))
    {
      return *error;
    }
    source = std::get<SourceQueueSet>(std::move(reopening));
    event = source.receive(std::chrono::seconds{1});
    if (const auto* error = std::get_if<Error>(&event))
    {
      return *error;
    }
    gap = std::get_if<DeliveryGap>(&event);
    if (!gap || gap->_queue != writer.id() || gap->_firstSequence != 1 || gap->_lastSequence != 4)
    {
      return Error{ErrorCode::InvalidState, "Reopening must repeat the unsettled gap", "lesson.reopen"};
    }
    std::cout << "Reopening repeats the unsettled gap.\n";
    bool acknowledged{};
    for (std::uint64_t sequence = 5; sequence <= 6; ++sequence)
    {
      event = source.receive(std::chrono::seconds{1});
      if (const auto* error = std::get_if<Error>(&event))
      {
        return *error;
      }
      const auto* delivery = std::get_if<Delivery>(&event);
      const auto* view = delivery ? &delivery->_message : std::get_if<MessageView>(&event);
      if (!view || view->_header._queueSequence != sequence)
      {
        return Error{ErrorCode::InvalidState, "Expected the protected resume message, then its successor", "lesson.receive"};
      }
      auto decoded = codec.decode(view->_payload);
      if (const auto* error = std::get_if<Error>(&decoded))
      {
        return *error;
      }
      const auto& values = std::get<std::vector<PayloadValue>>(decoded);
      if (values.size() != 1 || std::get<std::int64_t>(values[0]) != 100 + static_cast<std::int64_t>(sequence))
      {
        return Error{ErrorCode::InvalidState, "Unexpected Tick value", "lesson.decode"};
      }
      std::cout << "Delivery: Queue sequence " << sequence << ", value " << std::get<std::int64_t>(values[0]) << ".\n";
      if (delivery)
      {
        auto result = source.acknowledge(delivery->_token);
        if (const auto* error = std::get_if<Error>(&result))
        {
          return *error;
        }
        acknowledged = true;
      }
    }
    if (acknowledged)
    {
      auto prefix = writer.acknowledged_sequence();
      if (const auto* error = std::get_if<Error>(&prefix))
      {
        return *error;
      }
      if (std::get<std::uint64_t>(prefix) != 0)
      {
        return Error{ErrorCode::InvalidState, "Acknowledgment must not cross skipped work", "lesson.prefix"};
      }
      std::cout << "Conservative acknowledged prefix: 0.\n";
    }
    else
    {
      std::cout << "Unacknowledged delivery: no processing certificate.\n";
    }
    auto capturing = LogArchive::capture_live(created._session);
    if (const auto* error = std::get_if<Error>(&capturing))
    {
      return *error;
    }
    const auto archive = std::get<LogArchive>(std::move(capturing));
    if (archive.publication_count() != 6)
    {
      return Error{ErrorCode::InvalidState, "Loss must not remove accepted recordings", "lesson.replay"};
    }
    std::cout << "Replay retains all 6 accepted messages.\n";
    return source.close();
  }
}

int main(int argc, char** argv)
{
  if (argc != 2)
  {
    std::cerr << "Usage: " << argv[0] << " <configuration.toml>\n";
    return 1;
  }
  try
  {
    const auto result = run_lesson(argv[1]);
    if (const auto* error = std::get_if<angaria::Error>(&result))
    {
      std::cerr << (error->_code == angaria::ErrorCode::Conflict ? "Conflict: " : "Angaria error: ")
                << error->_path << ": " << error->_message << '\n';
      return 1;
    }
    return 0;
  }
  catch (const std::exception& error)
  {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
