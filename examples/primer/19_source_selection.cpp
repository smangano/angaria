// One Feed writes Quotes and Trades into a consumer's Source. The two Queues
// share a producer log but keep separate FIFO positions. Compare equal turns
// with Strict priority, Fair quotas and seeded random selection.
#include "angaria/runtime.h"
#include "angaria/payload.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <iostream>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace
{
  using namespace angaria;

  OperationResult publish_values(Task& feed, QueueWriter& writer, const BinaryPayloadCodec& codec,
                                  SchemaId schema, std::int64_t firstValue)
  {
    for (std::int64_t index = 0; index < 3; ++index)
    {
      auto encoded = codec.encode({firstValue + index});
      if (const auto* error = std::get_if<Error>(&encoded))
      {
        return *error;
      }
      const auto bytes = std::get<0>(std::move(encoded));
      MessageHeader header;
      header._schema = schema;
      header._payloadBytes = bytes.size();
      const MessageView outgoing{header, bytes};
      auto issued = feed.next_publication_id();
      if (const auto* error = std::get_if<Error>(&issued))
      {
        return *error;
      }
      const auto id = std::get<PublicationId>(issued);
      auto sending = writer.send(id, outgoing);
      if (const auto* error = std::get_if<Error>(&sending))
      {
        // In particular, uncertain acceptance must be resolved with this same
        // ID before a live application chooses to retry or advance.
        return *error;
      }
      const auto& sent = std::get<PublicationOutcome>(sending);
      if (sent._status != AcceptanceStatus::Accepted)
      {
        const auto reason = sent._destinations.empty() ? ErrorCode::InvalidState : sent._destinations.front()._reason;
        return Error{reason, "The bounded lesson expected an accepted publication", "lesson.send"};
      }
    }
    return std::monostate{};
  }

  OperationResult run_lesson(const std::filesystem::path& directory, std::string_view policyName,
                             SelectionPolicy selection)
  {
    SessionOptions options;
    options._name = "Choose among Source inputs";
    options._directory = directory;
    options._maxLogBytes = 1024 * 1024;
    options._producerLogBytes = 1024 * 1024;
    options._producerLogPublications = 64;
    options._limits = CapacityLimits{}.tasks(4).queues(4).source_sets(2)
        .memberships_per_set(4).fields(4).message_schemas(4).symbols(0).string_pool_bytes(0);
    options._defaults._ringCapacity = 4;
    TaskDescriptor feed;
    feed._name = "Feed";
    auto creation = Session::create(options, feed);
    if (const auto* error = std::get_if<Error>(&creation))
    {
      return *error;
    }
    auto created = std::get<CreatedSession>(std::move(creation));
    auto registry = created._creator.registry();
    TaskDescriptor worker;
    worker._name = "Worker";
    auto registeredWorker = registry.register_task(worker);
    if (const auto* error = std::get_if<Error>(&registeredWorker))
    {
      return *error;
    }
    const auto workerId = std::get<TaskId>(registeredWorker);
    SourceQueueSetDescriptor inputs;
    inputs._name = "Inputs";
    inputs._owner = workerId;
    inputs._selection = selection;
    inputs._acknowledgment = AcknowledgmentMode::Required;
    if (selection == SelectionPolicy::WeightedRandom)
    {
      // Freeze the seed for this lesson so its known backlog has an exact order.
      inputs._randomSeed = 0;
    }
    auto registeredSource = registry.register_source_set(inputs);
    if (const auto* error = std::get_if<Error>(&registeredSource))
    {
      return *error;
    }
    const auto sourceId = std::get<SourceQueueSetId>(registeredSource);
    std::array<QueueId, 2> queues;
    for (std::size_t index = 0; index < queues.size(); ++index)
    {
      QueueDescriptor queue;
      queue._name = index == 0 ? "Quotes" : "Trades";
      queue._producer = created._creator.claim()._task;
      queue._sourceSet = sourceId;
      queue._priority = index == 0 ? 1 : 2;
      queue._ringCapacity = 4;
      auto registration = registry.register_queue(queue);
      if (const auto* error = std::get_if<Error>(&registration))
      {
        return *error;
      }
      queues[index] = std::get<QueueId>(registration);
    }
    FieldDescriptor field;
    field._id = FieldId{0xee000001};
    field._name = "Value";
    field._base = EFieldBase::BASE_INT64;
    field._size = 8;
    auto registeredField = registry.register_field(field);
    if (const auto* error = std::get_if<Error>(&registeredField))
    {
      return *error;
    }
    MessageDescriptor sample;
    sample._name = "Sample";
    sample._schema = {MessageType{1}, 1};
    sample._fields = {field._id};
    auto registeredMessage = registry.register_message(sample);
    if (const auto* error = std::get_if<Error>(&registeredMessage))
    {
      return *error;
    }
    const auto schema = std::get<SchemaId>(registeredMessage);
    auto preparedCodec = BinaryPayloadCodec::from_registry(registry, schema, 64);
    if (const auto* error = std::get_if<Error>(&preparedCodec))
    {
      return *error;
    }
    const auto codec = std::get<BinaryPayloadCodec>(std::move(preparedCodec));
    auto activeSource = registry.activate_source_set(sourceId);
    if (const auto* error = std::get_if<Error>(&activeSource))
    {
      return *error;
    }
    for (const auto queue : queues)
    {
      auto activated = registry.activate_queue(queue);
      if (const auto* error = std::get_if<Error>(&activated))
      {
        return *error;
      }
    }
    // Setup is complete. The first writer opening seals the catalog.
    for (std::size_t index = 0; index < queues.size(); ++index)
    {
      auto opened = created._creator.open_writer(queues[index]);
      if (const auto* error = std::get_if<Error>(&opened))
      {
        return *error;
      }
      auto writer = std::get<QueueWriter>(std::move(opened));
      auto published = publish_values(created._creator, writer, codec, schema, index == 0 ? 101 : 201);
      if (const auto* error = std::get_if<Error>(&published))
      {
        return *error;
      }
    }
    auto attachedWorker = created._session.attach_task(workerId);
    if (const auto* error = std::get_if<Error>(&attachedWorker))
    {
      return *error;
    }
    auto consumer = std::get<Task>(std::move(attachedWorker));
    auto openedSource = consumer.open_source_set(sourceId);
    if (const auto* error = std::get_if<Error>(&openedSource))
    {
      return *error;
    }
    auto source = std::get<SourceQueueSet>(std::move(openedSource));
    std::cout << "Selection " << policyName << ": ";
    // Queue index 0 is Quotes, and 1 is Trades. Both are ready at the start.
    const std::array roundRobin{0u, 1u, 0u, 1u, 0u, 1u};
    const std::array strict{1u, 1u, 1u, 0u, 0u, 0u};
    const std::array fair{1u, 1u, 0u, 1u, 0u, 0u};
    const std::array weighted{1u, 0u, 1u, 1u, 0u, 0u};
    auto expectedOrder = strict;
    switch (selection)
    {
      case SelectionPolicy::Strict: break;
      case SelectionPolicy::RoundRobin: expectedOrder = roundRobin; break;
      case SelectionPolicy::Fair: expectedOrder = fair; break;
      case SelectionPolicy::WeightedRandom: expectedOrder = weighted; break;
    }
    std::array<std::uint64_t, 2> sequences{};
    for (std::size_t index = 0; index < expectedOrder.size(); ++index)
    {
      auto event = source.receive(std::chrono::seconds{1});
      if (const auto* error = std::get_if<Error>(&event))
      {
        return *error;
      }
      const auto* delivery = std::get_if<Delivery>(&event);
      if (!delivery || !delivery->_message._header._queue || !delivery->_message._header._queueSequence)
      {
        return Error{ErrorCode::InvalidState, "Expected an acknowledged message with its Queue header", "lesson.receive"};
      }
      const auto selected = *delivery->_message._header._queue == queues[0] ? 0u : 1u;
      const auto expected = expectedOrder[index];
      if (*delivery->_message._header._queue != queues[expected] ||
          *delivery->_message._header._queueSequence != ++sequences[selected])
      {
        return Error{ErrorCode::InvalidState, "Selection or per-Queue FIFO order differs from the lesson", "lesson.order"};
      }
      auto decoded = codec.decode(delivery->_message._payload);
      if (const auto* error = std::get_if<Error>(&decoded))
      {
        return *error;
      }
      const auto values = std::get<std::vector<PayloadValue>>(std::move(decoded));
      const auto expectedValue = static_cast<std::int64_t>((selected == 0 ? 100 : 200) + sequences[selected]);
      if (values.size() != 1 || std::get<std::int64_t>(values.front()) != expectedValue)
      {
        return Error{ErrorCode::InvalidState, "Decoded payload differs from its Queue sequence", "lesson.payload"};
      }
      std::cout << (index == 0 ? "" : ",") << (selected == 0 ? "Quotes" : "Trades");
      auto acknowledged = source.acknowledge(delivery->_token);
      if (const auto* error = std::get_if<Error>(&acknowledged))
      {
        return *error;
      }
      if (index == 0)
      {
        // Restart just the Source after one certified delivery. Its committed
        // per-Queue prefixes and selection state are saved. Reopening must
        // continue the expected order, including the next seeded random draw.
        // The Task stays attached here.
        auto closed = source.close();
        if (const auto* error = std::get_if<Error>(&closed))
        {
          return *error;
        }
        auto reopened = consumer.open_source_set(sourceId);
        if (const auto* error = std::get_if<Error>(&reopened))
        {
          return *error;
        }
        source = std::get<SourceQueueSet>(std::move(reopened));
      }
    }
    std::cout << '\n';
    std::cout << "Reopened Source: continued after each Queue's acknowledged prefix.\n";
    return source.close();
  }
}

int main(int argc, char** argv)
{
  using namespace angaria;
  const auto policyName = argc == 3 ? std::string_view{argv[2]} : std::string_view{};
  SelectionPolicy selection{};
  if (policyName == "round_robin")
  {
    selection = SelectionPolicy::RoundRobin;
  }
  else if (policyName == "strict")
  {
    selection = SelectionPolicy::Strict;
  }
  else if (policyName == "fair")
  {
    selection = SelectionPolicy::Fair;
  }
  else if (policyName == "weighted_random")
  {
    selection = SelectionPolicy::WeightedRandom;
  }
  else
  {
    std::cerr << "Usage: " << argv[0] << " <new-session-directory> round_robin|strict|fair|weighted_random\n";
    return 1;
  }
  try
  {
    const auto result = run_lesson(argv[1], policyName, selection);
    if (const auto* error = std::get_if<Error>(&result))
    {
      std::cerr << (error->_code == ErrorCode::Conflict ? "Conflict: " : "")
                << "Error " << static_cast<unsigned>(error->_code) << " at " << error->_path << ": " << error->_message << '\n';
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
