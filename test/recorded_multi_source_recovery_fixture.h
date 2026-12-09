#pragma once

// Private crash qualification supplies a sealed catalog directly. Applications
// establish the same ownership through the public Registry and Task API.
#include "recorded_acknowledged_fixture.h"

#include <array>
#include <memory>
#include <vector>

namespace angaria::test_support
{
  inline detail::recorded::RecordedSourceOptions recovery_source_options(
      const std::filesystem::path& directory, SelectionPolicy selection, bool sharedProducer,
      SessionId session = {0x0102030405060708, 0x1112131415161718}, bool acknowledged = true)
  {
    auto base = recorded_acknowledged_options(directory);
    base._log._header._session = session;
    auto catalog = *base._catalog;
    catalog._sources.front()._descriptor._selection = selection;
    catalog._sources.front()._descriptor._acknowledgment = acknowledged ? AcknowledgmentMode::Required : AcknowledgmentMode::None;
    if (selection == SelectionPolicy::WeightedRandom)
    {
      catalog._sources.front()._descriptor._randomSeed = 0;
    }
    catalog._sources.front()._members = {QueueId{10}, QueueId{11}};
    const auto definition = catalog._queues.front();
    catalog._queues.clear();
    if (!sharedProducer)
    {
      auto producer = catalog._tasks.front();
      producer._id = TaskId{8};
      producer._descriptor._name = "SecondProducer";
      catalog._tasks.push_back(std::move(producer));
    }
    for (std::uint16_t index = 0; index != 2; ++index)
    {
      auto queue = definition;
      queue._id = QueueId{static_cast<std::uint16_t>(10 + index)};
      queue._descriptor._name += std::to_string(index);
      queue._descriptor._producer = !sharedProducer && index == 1 ? TaskId{8} : TaskId{3};
      catalog._queues.push_back(std::move(queue));
    }
    detail::recorded::RecordedSourceOptions result;
    result._selection = selection;
    result._progressPath = directory / "multi-source.progress";
    for (std::uint16_t index = 0; index != 2; ++index)
    {
      auto input = base;
      input._acknowledged = acknowledged;
      input._queue = catalog._queues[index]._id;
      input._catalog = std::make_shared<const RegistrySnapshot>(catalog);
      input._connectionPath = directory / ("multi-queue-" + std::to_string(index));
      input._progressPath = result._progressPath;
      input._producerPaths = producer_log_paths(directory,
          "multi-producer-" + std::to_string(sharedProducer ? 0 : index));
      input._log._header._producer = catalog._queues[index]._descriptor._producer;
      input._log._queues = sharedProducer ? std::vector{QueueId{10}, QueueId{11}} : std::vector{input._queue};
      result._inputs.push_back(std::move(input));
    }
    return result;
  }

  inline std::vector<detail::recorded::RecordedProducer> create_recovery_senders(
      const detail::recorded::RecordedSourceOptions& options)
  {
    namespace recorded = detail::recorded;
    std::vector<std::shared_ptr<recorded::ProducerLog>> logs;
    for (std::size_t index = 0; index != options._inputs.size(); ++index)
    {
      const auto& input = options._inputs[index];
      if (index != 0 && input._producerPaths._log == options._inputs.front()._producerPaths._log)
      {
        logs.push_back(logs.front());
      }
      else
      {
        require_value(recorded::ProducerLog::create(input._producerPaths, input._log));
        logs.push_back(std::make_shared<recorded::ProducerLog>(require_value(
            recorded::ProducerLog::open_writer(input._producerPaths, input._log))));
      }
    }
    require_value(recorded::create_recorded_source(options));
    std::vector<recorded::RecordedProducer> result;
    for (std::size_t index = 0; index != options._inputs.size(); ++index)
    {
      result.push_back(require_value(recorded::RecordedProducer::open_shared(options._inputs[index], logs[index])));
    }
    return result;
  }

  inline PublicationId send_recovery_value(detail::recorded::RecordedProducer& sender,
      const detail::recorded::RecordedQueueOptions& input, std::uint64_t value)
  {
    const auto codec = recorded_queue_codec(input);
    const auto bytes = recorded_queue_payload(codec, value);
    const auto publication = require_value(sender.next_publication_id());
    require_recorded_send(sender.try_send(publication, recorded_queue_message(input, bytes)));
    return publication;
  }

  inline Delivery recovery_delivery(detail::recorded::RecordedSource& source,
      UtcTimestamp when = recorded_test_time(-23))
  {
    const auto result = require_value(source.try_receive(when));
    if (!result || !std::holds_alternative<Delivery>(*result))
    {
      throw std::runtime_error("Expected an acknowledged multi-input delivery");
    }
    return std::get<Delivery>(*result);
  }

  inline detail::recorded::ProgressOptions recovery_progress_options(
      const detail::recorded::RecordedSourceOptions& source)
  {
    auto result = recorded_progress_options(source._inputs.front());
    for (std::size_t index = 1; index != source._inputs.size(); ++index)
    {
      result._bindings.push_back(recorded_progress_options(source._inputs[index])._bindings.front());
    }
    return result;
  }
}
