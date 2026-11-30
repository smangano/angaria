// Public application roles for lesson 17's three-producer extension. The TOML
// file is the setup source; each process claims only its own logical Task.
#include "fan_in.h"

#include "angaria/payload.h"
#include "angaria/runtime.h"

#include <cstdint>
#include <iostream>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace native_pipeline
{
  using namespace angaria;

  OperationResult initialize_fan_in(const std::filesystem::path& configuration)
  {
    auto creation = Session::create_from_file(configuration, "Setup");
    if (const auto* error = std::get_if<Error>(&creation))
    {
      return *error;
    }
    auto created = std::get<CreatedSession>(std::move(creation));
    auto registry = created._session.registry();
    auto snapshot_result = registry.snapshot();
    if (const auto* error = std::get_if<Error>(&snapshot_result))
    {
      return *error;
    }
    const auto snapshot = std::get<RegistrySnapshot>(std::move(snapshot_result));
    if (snapshot._tasks.size() != 5 || snapshot._queues.size() != 3 || snapshot._sources.size() != 1 ||
        snapshot._messages.size() != 1 || snapshot._fields.size() != 3 || !snapshot._publishing.empty())
    {
      return Error{ErrorCode::InvalidConfiguration, "Use the three-feed fan-in TOML", "pipeline.fan_in.catalog"};
    }
    auto consumer_result = registry.find_task("Consumer");
    if (const auto* error = std::get_if<Error>(&consumer_result))
    {
      return *error;
    }
    const auto& source = snapshot._sources.front();
    if (source._descriptor._name != "ConsumerInputs" ||
        source._descriptor._owner != std::get<TaskId>(consumer_result) || source._members.size() != 3)
    {
      return Error{ErrorCode::InvalidConfiguration, "ConsumerInputs must own all three Queues", "pipeline.fan_in.source"};
    }
    for (std::size_t input = 0; input < feed_names.size(); ++input)
    {
      auto producer_result = registry.find_task(feed_names[input]);
      if (const auto* error = std::get_if<Error>(&producer_result))
      {
        return *error;
      }
      const auto& queue = snapshot._queues[input];
      if (queue._descriptor._name != tick_queues[input] ||
          queue._descriptor._producer != std::get<TaskId>(producer_result) ||
          queue._descriptor._sourceSet != source._id || queue._descriptor._priority != input + 1)
      {
        return Error{ErrorCode::InvalidConfiguration, "Each feed needs its own named Queue and priority", "pipeline.fan_in.queue"};
      }
    }
    std::cout << "FAN_IN initialized producers=3 queues=3 sources=1\n";
    return std::monostate{};
  }

  OperationResult publish_fan_in(const std::filesystem::path& configuration,
      std::uint32_t input, std::uint32_t first, std::uint32_t count, bool hold)
  {
    auto attachment = Session::attach_from_file(configuration);
    if (const auto* error = std::get_if<Error>(&attachment))
    {
      return *error;
    }
    auto session = std::get<Session>(std::move(attachment));
    auto task_result = session.attach_task(feed_names[input]);
    if (const auto* error = std::get_if<Error>(&task_result))
    {
      return *error;
    }
    auto feed = std::get<Task>(std::move(task_result));
    auto writer_result = feed.open_writer(tick_queues[input]);
    if (const auto* error = std::get_if<Error>(&writer_result))
    {
      return *error;
    }
    auto writer = std::get<QueueWriter>(std::move(writer_result));
    auto registry = session.registry();
    auto schema_result = registry.find_message("Tick", 1);
    if (const auto* error = std::get_if<Error>(&schema_result))
    {
      return *error;
    }
    const auto schema = std::get<SchemaId>(schema_result);
    auto codec_result = BinaryPayloadCodec::from_registry(registry, schema, 24);
    if (const auto* error = std::get_if<Error>(&codec_result))
    {
      return *error;
    }
    const auto codec = std::get<BinaryPayloadCodec>(std::move(codec_result));
    for (std::uint32_t number = first; number < first + count; ++number)
    {
      const auto price = std::uint64_t{10000} + input * 100 + number;
      auto encoding = codec.encode({std::uint64_t{input}, std::uint64_t{number}, price});
      if (const auto* error = std::get_if<Error>(&encoding))
      {
        return *error;
      }
      const auto bytes = std::get<std::vector<std::byte>>(std::move(encoding));
      auto issuing = feed.next_publication_id();
      if (const auto* error = std::get_if<Error>(&issuing))
      {
        return *error;
      }
      const auto publication = std::get<PublicationId>(issuing);
      MessageHeader header;
      header._schema = schema;
      header._payloadBytes = bytes.size();
      auto sending = writer.send(publication, MessageView{header, bytes});
      if (const auto* error = std::get_if<Error>(&sending))
      {
        if (error->_code != ErrorCode::OutcomeUnknown)
        {
          return *error;
        }
        // Keep the same identity when resolving uncertain acceptance. Do not
        // generate another message merely because the original call failed.
        auto lookup = feed.publication_status(publication);
        if (const auto* lookup_error = std::get_if<Error>(&lookup))
        {
          std::cerr << "Keep publication task=" << static_cast<unsigned>(publication._producer._task)
                    << " incarnation=" << publication._producer._incarnation
                    << " sequence=" << publication._sequence << " for same-ID resolution.\n";
          return *lookup_error;
        }
        sending = std::get<PublicationOutcome>(std::move(lookup));
      }
      const auto& outcome = std::get<PublicationOutcome>(sending);
      if (outcome._status != AcceptanceStatus::Accepted)
      {
        const auto reason = outcome._destinations.empty() ? ErrorCode::InvalidState : outcome._destinations.front()._reason;
        return Error{reason == ErrorCode::None ? ErrorCode::InvalidState : reason,
            "Feed stopped at its configured recording or Queue limit", "pipeline.fan_in.send"};
      }
      std::cout << "SENT input=" << input << " number=" << number << " price=" << price
                << " task=" << static_cast<unsigned>(publication._producer._task)
                << " incarnation=" << publication._producer._incarnation
                << " publication=" << publication._sequence << '\n';
    }
    if (hold)
    {
      // Keep the real producer claim alive until the coordinator replaces it.
      // These pipes carry application control only, never Tick payloads.
      std::cout << "READY fan-in-feed input=" << input << '\n' << std::flush;
      std::string line;
      std::getline(std::cin, line);
    }
    return std::monostate{};
  }

  OperationResult inspect_fan_in_progress(const std::filesystem::path& configuration, std::uint32_t input)
  {
    auto attachment = Session::attach_from_file(configuration);
    if (const auto* error = std::get_if<Error>(&attachment))
    {
      return *error;
    }
    auto session = std::get<Session>(std::move(attachment));
    auto task_result = session.attach_task(feed_names[input]);
    if (const auto* error = std::get_if<Error>(&task_result))
    {
      return *error;
    }
    auto feed = std::get<Task>(std::move(task_result));
    auto opening = feed.open_writer(tick_queues[input]);
    if (const auto* error = std::get_if<Error>(&opening))
    {
      return *error;
    }
    auto writer = std::get<QueueWriter>(std::move(opening));
    auto prefix = writer.acknowledged_sequence();
    if (const auto* error = std::get_if<Error>(&prefix))
    {
      if (error->_code != ErrorCode::UnsupportedPolicy)
      {
        return *error;
      }
      std::cout << "PROGRESS input=" << input << " acknowledged=unsupported\n";
      return std::monostate{};
    }
    std::cout << "PROGRESS input=" << input << " acknowledged=" << std::get<std::uint64_t>(prefix) << '\n';
    return std::monostate{};
  }
}
