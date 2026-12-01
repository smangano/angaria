// One process owns the Source and handles messages from every feed. A copied
// Message keeps its header/bytes; only Delivery carries an ACK obligation.
#include "fan_in.h"

#include "angaria/log.h"
#include "angaria/payload.h"
#include "angaria/runtime.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace native_pipeline
{
  using namespace angaria;

  OperationResult consume_fan_in(const std::filesystem::path& configuration,
      std::uint32_t count, std::string_view hold)
  {
    auto attachment = Session::attach_from_file(configuration);
    if (const auto* error = std::get_if<Error>(&attachment))
    {
      return *error;
    }
    auto session = std::get<Session>(std::move(attachment));
    auto task_result = session.attach_task("Consumer");
    if (const auto* error = std::get_if<Error>(&task_result))
    {
      return *error;
    }
    auto consumer = std::get<Task>(std::move(task_result));
    auto registry = session.registry();
    std::array<QueueId, 3> queues{};
    std::array<TaskId, 3> producers{};
    for (std::size_t input = 0; input < queues.size(); ++input)
    {
      auto finding_queue = registry.find_queue(tick_queues[input]);
      if (const auto* error = std::get_if<Error>(&finding_queue))
      {
        return *error;
      }
      queues[input] = std::get<QueueId>(finding_queue);
      auto finding_task = registry.find_task(feed_names[input]);
      if (const auto* error = std::get_if<Error>(&finding_task))
      {
        return *error;
      }
      producers[input] = std::get<TaskId>(finding_task);
    }
    auto schema_result = registry.find_message("Tick", 1);
    if (const auto* error = std::get_if<Error>(&schema_result))
    {
      return *error;
    }
    auto codec_result = BinaryPayloadCodec::from_registry(registry, std::get<SchemaId>(schema_result), 24);
    if (const auto* error = std::get_if<Error>(&codec_result))
    {
      return *error;
    }
    const auto codec = std::get<BinaryPayloadCodec>(std::move(codec_result));
    auto opening = consumer.open_source_set("ConsumerInputs");
    if (const auto* error = std::get_if<Error>(&opening))
    {
      return *error;
    }
    auto source = std::get<SourceQueueSet>(std::move(opening));
    std::cout << "READY fan-in-consumer incarnation=" << consumer.claim()._incarnation << '\n' << std::flush;
    // A replacement can begin beyond sequence one. Its first observation is
    // established by Angaria's retained progress; check continuity after that.
    std::array<std::optional<std::uint64_t>, 3> covered{};
    std::uint32_t received{};
    std::uint32_t gaps{};
    bool held{};
    while (received != count)
    {
      auto event = source.receive(std::chrono::seconds{5});
      if (const auto* error = std::get_if<Error>(&event))
      {
        return *error;
      }
      if (const auto* gap = std::get_if<DeliveryGap>(&event))
      {
        const auto found = std::find(queues.begin(), queues.end(), gap->_queue);
        if (found == queues.end())
        {
          return Error{ErrorCode::InvalidState, "Gap belongs to an unknown input", "pipeline.fan_in.gap"};
        }
        const auto input = static_cast<std::size_t>(found - queues.begin());
        if ((covered[input] && gap->_firstSequence != *covered[input] + 1) ||
            gap->_lastSequence < gap->_firstSequence)
        {
          return Error{ErrorCode::InvalidState, "Gap must cover the next exact skipped range", "pipeline.fan_in.gap"};
        }
        covered[input] = gap->_lastSequence;
        ++gaps;
        std::cout << "GAP input=" << input << " first=" << gap->_firstSequence
                  << " last=" << gap->_lastSequence << '\n';
        if (!held && hold == "--hold-gap")
        {
          // Returning a gap does not certify processing. Kill here to show
          // that replacement repeats the still-unsettled range exactly.
          held = true;
          std::cout << "READY fan-in-gap\n" << std::flush;
          std::string line;
          if (!std::getline(std::cin, line))
          {
            return Error{ErrorCode::InvalidState, "Control input ended at the gap", "pipeline.fan_in.control"};
          }
        }
        continue;
      }
      const auto* delivery = std::get_if<Delivery>(&event);
      const auto* view = delivery ? &delivery->_message : std::get_if<MessageView>(&event);
      if (!view || !view->_header._queue || !view->_header._queueSequence)
      {
        return Error{ErrorCode::InvalidState, "Expected a Tick before the receive deadline", "pipeline.fan_in.receive"};
      }
      auto copying = view->copy_message(24);
      if (const auto* error = std::get_if<Error>(&copying))
      {
        return *error;
      }
      const auto message = std::get<Message>(std::move(copying));
      if (message._header != view->_header)
      {
        return Error{ErrorCode::InvalidState, "The owning copy changed its header", "pipeline.fan_in.copy"};
      }
      auto decoding = message.decode(codec);
      if (const auto* error = std::get_if<Error>(&decoding))
      {
        return *error;
      }
      const auto values = std::get<std::vector<PayloadValue>>(std::move(decoding));
      if (values.size() != 3 || !std::holds_alternative<std::uint64_t>(values[0]) ||
          !std::holds_alternative<std::uint64_t>(values[1]) || !std::holds_alternative<std::uint64_t>(values[2]))
      {
        return Error{ErrorCode::SchemaConflict, "Tick must contain FeedIndex, Number and PriceTicks", "pipeline.fan_in.decode"};
      }
      const auto input = std::get<std::uint64_t>(values[0]);
      const auto number = std::get<std::uint64_t>(values[1]);
      const auto price = std::get<std::uint64_t>(values[2]);
      const auto& header = message._header;
      const auto& publication = header._publication;
      if (input >= queues.size() || header._queue != queues[input] || publication._producer._task != producers[input] ||
          header._queueSequence != number || number == 0 ||
          (covered[input] && number != *covered[input] + 1) || price != 10000 + input * 100 + number ||
          !header._enqueuedAt || !header._dequeuedAt || header._consumer != consumer.claim())
      {
        return Error{ErrorCode::InvalidState, "Tick payload, FIFO position or standard header differs", "pipeline.fan_in.message"};
      }
      covered[input] = number;
      std::cout << "RECEIVED input=" << input << " number=" << number << " price=" << price
                << " task=" << static_cast<unsigned>(publication._producer._task)
                << " incarnation=" << publication._producer._incarnation << " publication=" << publication._sequence
                << " queue_sequence=" << *header._queueSequence
                << " issuance=" << (delivery ? delivery->_token._issuance : 0) << " copied=yes\n";
      if (!held && hold == "--hold-first")
      {
        // No application action or ACK precedes this flushed marker. A killed
        // Required consumer leaves Pending work; None has no processing token.
        held = true;
        std::cout << "READY fan-in-before-process\n" << std::flush;
        std::string line;
        if (!std::getline(std::cin, line))
        {
          return Error{ErrorCode::InvalidState, "Control input ended before processing", "pipeline.fan_in.control"};
        }
      }
      if (delivery)
      {
        auto acknowledgment = source.acknowledge(delivery->_token);
        if (const auto* error = std::get_if<Error>(&acknowledgment))
        {
          return *error;
        }
        std::cout << "ACK input=" << input << " number=" << number << '\n';
      }
      else
      {
        std::cout << "NO_ACK input=" << input << " number=" << number << '\n';
      }
      ++received;
    }
    std::cout << "CONSUMED messages=" << received << " gaps=" << gaps << '\n';
    return source.close();
  }

  OperationResult replay_fan_in(const std::filesystem::path& configuration)
  {
    auto attachment = Session::attach_from_file(configuration);
    if (const auto* error = std::get_if<Error>(&attachment))
    {
      return *error;
    }
    auto session = std::get<Session>(std::move(attachment));
    auto registry = session.registry();
    auto schema_result = registry.find_message("Tick", 1);
    if (const auto* error = std::get_if<Error>(&schema_result))
    {
      return *error;
    }
    auto codec_result = BinaryPayloadCodec::from_registry(registry, std::get<SchemaId>(schema_result), 24);
    if (const auto* error = std::get_if<Error>(&codec_result))
    {
      return *error;
    }
    const auto codec = std::get<BinaryPayloadCodec>(std::move(codec_result));
    auto capturing = LogArchive::capture_live(session);
    if (const auto* error = std::get_if<Error>(&capturing))
    {
      return *error;
    }
    const auto archive = std::get<LogArchive>(std::move(capturing));
    auto cursor_result = archive.publications();
    if (const auto* error = std::get_if<Error>(&cursor_result))
    {
      return *error;
    }
    auto cursor = std::get<LogCursor>(std::move(cursor_result));
    for (;;)
    {
      auto reading = cursor.read_next();
      if (const auto* error = std::get_if<Error>(&reading))
      {
        return *error;
      }
      const auto record = std::get<std::optional<LogRecord>>(std::move(reading));
      if (!record)
      {
        break;
      }
      auto decoding = record->_message.decode(codec);
      if (const auto* error = std::get_if<Error>(&decoding))
      {
        return *error;
      }
      const auto values = std::get<std::vector<PayloadValue>>(std::move(decoding));
      if (values.size() != 3 || !std::holds_alternative<std::uint64_t>(values[0]) ||
          !std::holds_alternative<std::uint64_t>(values[1]) || !std::holds_alternative<std::uint64_t>(values[2]) ||
          record->_destinations.size() != 1)
      {
        return Error{ErrorCode::InvalidState, "Expected one recorded Tick destination", "pipeline.fan_in.replay"};
      }
      const auto& header = record->_message._header;
      std::cout << "REPLAY input=" << std::get<std::uint64_t>(values[0])
                << " number=" << std::get<std::uint64_t>(values[1])
                << " price=" << std::get<std::uint64_t>(values[2])
                << " task=" << static_cast<unsigned>(header._publication._producer._task)
                << " incarnation=" << header._publication._producer._incarnation
                << " publication=" << header._publication._sequence
                << " queue_sequence=" << record->_destinations.front()._queueSequence << '\n';
    }
    std::cout << "RECORDED messages=" << archive.publication_count() << '\n';
    return std::monostate{};
  }
}
