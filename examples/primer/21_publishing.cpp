// One publisher uses the policy from TOML. Each Source returns its own
// Queue credit and acknowledges its own work.
#include "angaria/payload.h"
#include "angaria/runtime.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <iostream>
#include <span>
#include <utility>
#include <variant>
#include <vector>

namespace
{
  using namespace angaria;

  Result<PublicationReport> publish_tick(PublishingQueueSet& publisher, const BinaryPayloadCodec& codec,
      SchemaId schema, PublicationId publication, std::int64_t price, std::span<DestinationOutcome> outcomes)
  {
    auto encoding = codec.encode({price});
    if (const auto* error = std::get_if<Error>(&encoding))
    {
      return *error;
    }
    const auto& bytes = std::get<std::vector<std::byte>>(encoding);
    MessageHeader header;
    header._schema = schema;
    header._payloadBytes = bytes.size();
    const auto report = publisher.publish(publication, MessageView{header, bytes}, outcomes);
    if (report._error != ErrorCode::None)
    {
      // Stop with the original ID on an uncertain outcome. Issuing a new ID
      // could record the same application work twice.
      std::cerr << "Publish operation stopped for producer sequence " << publication._sequence << '\n';
      return Error{report._error, "Could not publish this Tick", "lesson.publish"};
    }
    return report;
  }

  OperationResult receive_tick(SourceQueueSet& source, const BinaryPayloadCodec& codec, PublicationId publication,
      const DestinationOutcome& destination, std::int64_t price)
  {
    auto event = source.receive(std::chrono::seconds{1});
    if (const auto* error = std::get_if<Error>(&event))
    {
      return *error;
    }
    const auto* delivery = std::get_if<Delivery>(&event);
    if (!delivery || !destination._queueSequence || delivery->_message._header._publication != publication ||
        delivery->_message._header._queue != destination._queue ||
        delivery->_message._header._queueSequence != *destination._queueSequence)
    {
      return Error{ErrorCode::InvalidState, "Expected the accepted delivery for this Queue", "lesson.receive"};
    }
    auto decoding = codec.decode(delivery->_message._payload);
    if (const auto* error = std::get_if<Error>(&decoding))
    {
      return *error;
    }
    const auto& values = std::get<std::vector<PayloadValue>>(decoding);
    if (values.size() != 1 || values.front() != PayloadValue{price})
    {
      return Error{ErrorCode::InvalidState, "Expected the Tick value before acknowledgment", "lesson.decode"};
    }
    // Use this Source's borrowed message and token before closing the Source.
    return source.acknowledge(delivery->_token);
  }

  bool accepted_pair(const PublicationReport& report, PublicationId publication, QueueId audit, QueueId strategy,
      std::uint64_t sequence)
  {
    return report._publication == publication && report._status == PublicationStatus::Accepted &&
           report._destinations.size() == 2 && report._destinations[0]._queue == audit &&
           report._destinations[1]._queue == strategy &&
           report._destinations[0]._status == DestinationStatus::Accepted &&
           report._destinations[1]._status == DestinationStatus::Accepted &&
           report._destinations[0]._queueSequence == sequence && report._destinations[1]._queueSequence == sequence;
  }

  bool partial_pair(const PublicationReport& report, PublicationId publication, QueueId audit, QueueId strategy)
  {
    return report._publication == publication && report._status == PublicationStatus::Partial &&
           report._destinations.size() == 2 && report._destinations[0]._queue == audit &&
           report._destinations[0]._status == DestinationStatus::Rejected &&
           report._destinations[0]._reason == ErrorCode::QueueFull && !report._destinations[0]._queueSequence &&
           report._destinations[1]._queue == strategy && report._destinations[1]._status == DestinationStatus::Accepted &&
           report._destinations[1]._reason == ErrorCode::None && report._destinations[1]._queueSequence == 2;
  }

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
    auto auditQueue = registry.find_queue("ToAudit");
    if (const auto* error = std::get_if<Error>(&auditQueue))
    {
      return *error;
    }
    auto strategyQueue = registry.find_queue("ToStrategy");
    if (const auto* error = std::get_if<Error>(&strategyQueue))
    {
      return *error;
    }
    auto publishing = created._creator.open_publishing_set("QuoteUpdates");
    if (const auto* error = std::get_if<Error>(&publishing))
    {
      return *error;
    }
    auto publisher = std::get<PublishingQueueSet>(std::move(publishing));
    auto description = registry.describe_publishing_set(publisher.id());
    if (const auto* error = std::get_if<Error>(&description))
    {
      return *error;
    }
    const bool partial = std::get<PublishingQueueSetDescriptor>(description)._acceptance == AcceptancePolicy::Partial;
    const auto auditId = std::get<QueueId>(auditQueue);
    const auto strategyId = std::get<QueueId>(strategyQueue);
    auto auditAttachment = created._session.attach_task("Audit");
    if (const auto* error = std::get_if<Error>(&auditAttachment))
    {
      return *error;
    }
    auto auditTask = std::get<Task>(std::move(auditAttachment));
    auto auditOpening = auditTask.open_source_set("AuditInputs");
    if (const auto* error = std::get_if<Error>(&auditOpening))
    {
      return *error;
    }
    auto audit = std::get<SourceQueueSet>(std::move(auditOpening));
    auto strategyAttachment = created._session.attach_task("Strategy");
    if (const auto* error = std::get_if<Error>(&strategyAttachment))
    {
      return *error;
    }
    auto strategyTask = std::get<Task>(std::move(strategyAttachment));
    auto strategyOpening = strategyTask.open_source_set("StrategyInputs");
    if (const auto* error = std::get_if<Error>(&strategyOpening))
    {
      return *error;
    }
    auto strategy = std::get<SourceQueueSet>(std::move(strategyOpening));

    auto issued = created._creator.next_publication_id();
    if (const auto* error = std::get_if<Error>(&issued))
    {
      return *error;
    }
    const auto first = std::get<PublicationId>(issued);
    std::array<DestinationOutcome, 2> outcomes;
    const auto initial = publish_tick(publisher, codec, schema, first, 101, outcomes);
    if (const auto* error = std::get_if<Error>(&initial))
    {
      return *error;
    }
    if (!accepted_pair(std::get<PublicationReport>(initial), first, auditId, strategyId, 1))
    {
      return Error{ErrorCode::InvalidState, "Expected both Queue sequences to start at one", "lesson.first"};
    }
    std::cout << "Published one Tick to Audit and Strategy at Queue sequence 1.\n";

    // Save the accepted rows before reusing the caller-owned output buffer.
    const auto firstOutcomes = outcomes;
    if (auto result = receive_tick(strategy, codec, first, firstOutcomes[1], 101);
        std::get_if<Error>(&result))
    {
      return std::get<Error>(std::move(result));
    }
    issued = created._creator.next_publication_id();
    if (const auto* error = std::get_if<Error>(&issued))
    {
      return *error;
    }
    const auto second = std::get<PublicationId>(issued);
    const auto blocked = publish_tick(publisher, codec, schema, second, 102, outcomes);
    if (const auto* error = std::get_if<Error>(&blocked))
    {
      return *error;
    }
    const auto& report = std::get<PublicationReport>(blocked);
    if (partial)
    {
      if (!partial_pair(report, second, auditId, strategyId))
      {
        return Error{ErrorCode::InvalidState, "Expected only Strategy to accept the second Tick", "lesson.credit"};
      }
      if (auto result = receive_tick(strategy, codec, second, outcomes[1], 102); std::get_if<Error>(&result))
      {
        return std::get<Error>(std::move(result));
      }
      std::cout << "Audit is full. Strategy accepted the second Tick at Queue sequence 2.\n";
    }
    else
    {
      if (report._status != PublicationStatus::Rejected || report._destinations.size() != 2 ||
          outcomes[0]._reason != ErrorCode::QueueFull || outcomes[0]._status != DestinationStatus::Rejected ||
          outcomes[1]._reason != ErrorCode::AcceptanceAborted || outcomes[1]._status != DestinationStatus::Rejected ||
          outcomes[0]._queueSequence || outcomes[1]._queueSequence)
      {
        return Error{ErrorCode::InvalidState, "Expected Audit credit to block both routes", "lesson.credit"};
      }
      const auto empty = strategy.receive();
      if (const auto* error = std::get_if<Error>(&empty))
      {
        return *error;
      }
      if (!std::holds_alternative<ReceiveTimeout>(empty))
      {
        return Error{ErrorCode::InvalidState, "A rejected publication reached Strategy", "lesson.atomicity"};
      }
      std::cout << "Audit is full. The second Tick reached neither Queue.\n";
    }

    if (auto result = receive_tick(audit, codec, first, firstOutcomes[0], 101);
        std::get_if<Error>(&result))
    {
      return std::get<Error>(std::move(result));
    }
    // Repeat the same ID and content after credit returns. A committed
    // publication reports what has already been accepted. A wholly rejected one can try again.
    const auto resubmitted = publish_tick(publisher, codec, schema, second, 102, outcomes);
    if (const auto* error = std::get_if<Error>(&resubmitted))
    {
      return *error;
    }
    if (partial)
    {
      if (!partial_pair(std::get<PublicationReport>(resubmitted), second, auditId, strategyId))
      {
        return Error{ErrorCode::InvalidState, "Repeating a committed ID changed its outcome", "lesson.repeat"};
      }
      const auto status = created._creator.publication_status(second, outcomes);
      if (status._error != ErrorCode::None)
      {
        return Error{status._error, "Could not look up the second Tick", "lesson.status"};
      }
      if (!partial_pair(status, second, auditId, strategyId))
      {
        return Error{ErrorCode::InvalidState, "Expected the original Partial outcome from lookup", "lesson.status"};
      }
      const auto empty = audit.receive();
      if (const auto* error = std::get_if<Error>(&empty))
      {
        return *error;
      }
      if (!std::holds_alternative<ReceiveTimeout>(empty))
      {
        return Error{ErrorCode::InvalidState, "A previously rejected route reached Audit", "lesson.repeat"};
      }
      std::cout << "Lookup and repeated publish report the same Partial outcome. Audit received no second Tick.\n";

      // Only Audit needs new credit. Retry refers to the committed Tick, so Feed
      // keeps its original ID and passes no new payload.
      const std::array retryQueues{auditId};
      const auto retried = publisher.retry(second, retryQueues, outcomes);
      if (retried._error != ErrorCode::None)
      {
        return Error{retried._error, "Could not retry the Audit route", "lesson.retry"};
      }
      if (!accepted_pair(retried, second, auditId, strategyId, 2))
      {
        return Error{ErrorCode::InvalidState, "Expected cumulative acceptance at sequence two", "lesson.retry"};
      }
      if (auto result = receive_tick(audit, codec, second, outcomes[0], 102); std::get_if<Error>(&result))
      {
        return std::get<Error>(std::move(result));
      }
      std::cout << "Explicit retry delivered the original second Tick to Audit at Queue sequence 2.\n";

      const auto repeatedRetry = publisher.retry(second, retryQueues, outcomes);
      if (repeatedRetry._error != ErrorCode::None)
      {
        return Error{repeatedRetry._error, "Could not resolve the repeated Audit retry", "lesson.retry"};
      }
      if (!accepted_pair(repeatedRetry, second, auditId, strategyId, 2))
      {
        return Error{ErrorCode::InvalidState, "Repeating a successful retry changed the result", "lesson.retry"};
      }
      std::cout << "Repeating the retry returns both accepted outcomes at their existing sequences.\n";
    }
    else
    {
      if (!accepted_pair(std::get<PublicationReport>(resubmitted), second, auditId, strategyId, 2))
      {
        return Error{ErrorCode::InvalidState, "Expected the same ID to reach both Queues at sequence two", "lesson.resubmit"};
      }
      if (auto result = receive_tick(audit, codec, second, outcomes[0], 102); std::get_if<Error>(&result))
      {
        return std::get<Error>(std::move(result));
      }
      if (auto result = receive_tick(strategy, codec, second, outcomes[1], 102); std::get_if<Error>(&result))
      {
        return std::get<Error>(std::move(result));
      }
      std::cout << "After Audit returns credit, the same ID reaches both Queues at sequence 2.\n";
    }
    auto auditClosing = audit.close();
    if (const auto* error = std::get_if<Error>(&auditClosing))
    {
      return *error;
    }
    return strategy.close();
  }
} // namespace

int main(int argc, char** argv)
{
  if (argc != 2)
  {
    std::cerr << "Usage: " << argv[0] << " <publishing.toml>\n";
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
