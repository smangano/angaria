#pragma once

// Private, sealed test topology for the production Publishing, Source and
// producer-log implementations. Public applications use Session and Registry
// to establish these bindings and never construct this catalog themselves.
#include "recorded_queue_fixture.h"
#include "payload_binding.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>

namespace angaria::test_support
{
  inline constexpr PublishingQueueSetId recorded_publishing_set{9};
  // Deliberately differs from numeric Queue order.
  inline constexpr std::array recorded_publishing_routes{QueueId{4}, QueueId{7}, QueueId{5}};
  inline constexpr std::uint64_t recorded_publishing_test_value = 42;
  inline constexpr std::array recorded_publishing_opaque_bytes{
      std::byte{0xff}, std::byte{}, std::byte{0x15}, std::byte{0x81}, std::byte{}};

  inline MessageView recorded_publishing_opaque_message(const detail::recorded::RecordedQueueOptions& route)
  {
    auto message = recorded_queue_message(route, recorded_publishing_opaque_bytes);
    message._header._format = PayloadFormat::OpaqueBytes;
    return message;
  }

  class RecordedPublishingFixture
  {
  public:
    explicit RecordedPublishingFixture(const std::filesystem::path& directory,
        AcceptancePolicy policy = AcceptancePolicy::Partial, std::uint64_t capacity = 1,
        DeliveryPolicy thirdDelivery = DeliveryPolicy::RecoverFromLog,
        PayloadProfile profile = PayloadProfile::FixedBinary)
    {
      namespace recorded = detail::recorded;
      auto base = recorded_queue_options(directory, capacity);
      if (profile == PayloadProfile::BoundedBytes)
      {
        auto& descriptor = edit_recorded_catalog(base)._messages.front()._descriptor;
        descriptor._fields.clear();
        descriptor._payloadProfile = profile;
        descriptor._maxPayloadBytes = 7;
        base._log._header._requiredFeatures |= recorded::bounded_bytes_log_feature;
        base._log._payloadBindings = std::make_shared<const std::vector<detail::PayloadBinding>>(
            std::vector{require_value(detail::PayloadBinding::from_snapshot(*base._catalog, base._schema,
                base._schemaReference, base._log._header._fileBytes))});
      }
      auto catalog = *base._catalog;
      catalog._tasks.resize(1);
      catalog._sources.clear();
      catalog._queues.clear();
      const auto registered = catalog._tasks.front()._registration;
      const auto producer = base._log._header._producer;
      const auto add_route = [&](QueueId id, SourceQueueSetId source, TaskId consumer, TaskId writer,
          SelectionPolicy selection, bool acknowledged, DeliveryPolicy delivery)
      {
        auto options = base;
        options._connectionPath = directory / ("publishing-queue-" + std::to_string(static_cast<unsigned>(id)));
        options._queue = id;
        options._source = source;
        options._consumer = consumer;
        options._acknowledged = acknowledged;
        options._delivery = delivery;

        const auto suffix = std::to_string(static_cast<unsigned>(consumer));
        catalog._tasks.push_back({consumer, TaskDescriptor{"Consumer" + suffix}, registered});
        auto sourceDefinition = base._catalog->_sources.front();
        sourceDefinition._id = source;
        sourceDefinition._descriptor._name = "Source" + suffix;
        sourceDefinition._descriptor._owner = consumer;
        sourceDefinition._descriptor._selection = selection;
        sourceDefinition._descriptor._acknowledgment =
            acknowledged ? AcknowledgmentMode::Required : AcknowledgmentMode::None;
        sourceDefinition._members = {id};
        catalog._sources.push_back(std::move(sourceDefinition));
        auto queueDefinition = base._catalog->_queues.front();
        queueDefinition._id = id;
        queueDefinition._descriptor._name = "Queue" + suffix;
        queueDefinition._descriptor._producer = writer;
        queueDefinition._descriptor._sourceSet = source;
        queueDefinition._descriptor._delivery = delivery;
        catalog._queues.push_back(std::move(queueDefinition));
        return options;
      };

      const auto reliable = DeliveryPolicy::RecoverFromLog;
      _queues[0] = add_route(recorded_publishing_routes[0], SourceQueueSetId{2}, TaskId{6}, producer,
          SelectionPolicy::Strict, true, reliable);
      _queues[1] = add_route(recorded_publishing_routes[1], SourceQueueSetId{3}, TaskId{7}, producer,
          SelectionPolicy::RoundRobin, false, reliable);
      _queues[2] = add_route(recorded_publishing_routes[2], SourceQueueSetId{4}, TaskId{8}, producer,
          SelectionPolicy::Fair, true, thirdDelivery);

      constexpr TaskId unrelated{11};
      catalog._tasks.push_back({unrelated, TaskDescriptor{"IndependentProducer"}, registered});
      _independent = add_route(QueueId{10}, SourceQueueSetId{5}, TaskId{12}, unrelated,
          SelectionPolicy::Strict, false, reliable);
      _independent._log._header._producer = unrelated;
      _independent._log._queues = {_independent._queue};
      _independent._producerPaths = producer_log_paths(directory, "independent-producer");

      PublishingQueueSetDescriptor publisher;
      publisher._name = "TestPublishing";
      publisher._owner = producer;
      publisher._acceptance = policy;
      publisher._destinations.assign(recorded_publishing_routes.begin(), recorded_publishing_routes.end());
      catalog._publishing.push_back({recorded_publishing_set, std::move(publisher), registered,
                                   EntityState::Active, base._topologyRevision});

      auto publishingLog = base._log;
      publishingLog._queues.assign(recorded_publishing_routes.begin(), recorded_publishing_routes.end());
      enable_producer_publishing(publishingLog, recorded_publishing_set, recorded_publishing_routes,
                                  base._topologyRevision, policy);
      if (policy == AcceptancePolicy::Partial)
      {
        publishingLog._header._requiredFeatures |= recorded::publishing_retry_log_feature;
      }
      for (auto& route : _queues)
      {
        route._log = publishingLog;
        route._catalog = std::make_shared<const RegistrySnapshot>(catalog);
      }
      _independent._catalog = std::make_shared<const RegistrySnapshot>(std::move(catalog));
    }

    const detail::recorded::RecordedQueueOptions& queue(std::size_t index) const
    {
      return _queues.at(index);
    }

    const detail::recorded::RecordedQueueOptions& independent_queue() const
    {
      return _independent;
    }

    void create() const
    {
      namespace recorded = detail::recorded;
      const auto& first = _queues.front();
      require_value(recorded::ProducerLog::create(first._producerPaths, first._log));
      for (const auto& route : _queues)
      {
        require_value(recorded::create_recorded_connection(route));
      }
      require_value(recorded::create_recorded_queue(_independent));
    }

    std::shared_ptr<detail::recorded::ProducerLog> open_writer(
        detail::recorded::RecordedQueueObserver* observer = nullptr) const
    {
      namespace recorded = detail::recorded;
      const auto& first = _queues.front();
      return std::make_shared<recorded::ProducerLog>(
          require_value(recorded::ProducerLog::open_writer(first._producerPaths, first._log, observer)));
    }

    detail::recorded::RecordedPublishing open_publisher(std::shared_ptr<detail::recorded::ProducerLog> log,
        detail::recorded::RecordedQueueObserver* observer = nullptr) const
    {
      namespace recorded = detail::recorded;
      const auto& options = _queues.front()._log;
      const std::array<const recorded::RecordedQueueOptions*, 3> routes{&_queues[0], &_queues[1], &_queues[2]};
      return require_value(recorded::RecordedPublishing::open_shared(
          {options._publishingSets, &options.publishing_sets().front()}, routes, std::move(log), observer));
    }

    detail::recorded::RecordedSource open_source(std::size_t index) const
    {
      namespace recorded = detail::recorded;
      const auto& input = queue(index);
      const auto selection = input._catalog->_sources[index]._descriptor._selection.value();
      return require_value(recorded::RecordedSource::open({{input}, selection, input._progressPath}));
    }

  private:
    std::array<detail::recorded::RecordedQueueOptions, recorded_publishing_routes.size()> _queues;
    detail::recorded::RecordedQueueOptions _independent;
  };

  // Qualification observes the connection format's live descriptor stamp
  // through the native atomic adapter. Messages still use the production API.
  inline std::uint64_t recorded_publishing_ring_stamp(const detail::recorded::RecordedQueueOptions& options,
      std::uint64_t sequence)
  {
    constexpr std::uint64_t prefix = 4096;
    constexpr std::uint64_t stride = 64;
    auto file = require_value(detail::mapped::NativeFile::open_existing(
        options._connectionPath, detail::mapped::FileAccess::ReadOnly));
    auto mapping = require_value(file.map_read_only(prefix + (sequence - 1) % options._capacity * stride, 8));
    return require_value(detail::mapped::AtomicReadWord::bind(require_value(mapping.bytes()), 0)).load_acquire();
  }
} // namespace angaria::test_support
