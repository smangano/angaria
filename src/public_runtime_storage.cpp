#include "public_runtime_storage.h"
#include "source_selection_policy.h"
#include "topology_policy.h"

#include "angaria/detail/checked_arithmetic.h"
#include "angaria/detail/field_representation.h"
#include "angaria/detail/identity_helpers.h"
#include "ephemeral_geometry.h"
#include "payload_binding.h"
#include "text_pool_storage.h"
#include "topology_state.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

namespace angaria::detail
{
  namespace
  {
    std::uint64_t seal_revision(RuntimeAccess& access)
    {
      const auto seal = access.read_words(mapped::catalog_seal_offset, 1).front();
      if (seal != 0 && seal != access._snapshot._revision)
      {
        runtime_fail(ErrorCode::IoError, "registry.seal", "Sealed catalog revision differs from the administrative Registry");
      }
      return seal;
    }

    std::filesystem::path resource_path(const std::filesystem::path& directory,
                                         const char* kind, std::uint16_t id, const char* suffix)
    {
      return directory / (std::string{kind} + std::to_string(id) + suffix);
    }

    void remove_unpublished_resource(const std::filesystem::path& path)
    {
      std::error_code error;
      const auto status = std::filesystem::symlink_status(path, error);
      if (error && error != std::errc::no_such_file_or_directory)
      {
        runtime_fail(ErrorCode::IoError, "registry.bootstrap", error.message());
      }
      if (status.type() == std::filesystem::file_type::not_found)
      {
        return;
      }
      if (status.type() != std::filesystem::file_type::regular)
      {
        runtime_fail(ErrorCode::IoError, "registry.bootstrap", "Unpublished messaging resource is not a regular file");
      }
      if (!std::filesystem::remove(path))
      {
        runtime_fail(ErrorCode::IoError, "registry.bootstrap", "Unpublished messaging resource could not be removed");
      }
    }

    void bootstrap_resources(const RecordedSessionResources& resources)
    {
      // The caller holds the administrative gate and the seal is still zero.
      // No endpoint can have escaped. A crash before sealing therefore permits
      // rebuilding exactly these unpublished resources, without a migration or
      // partial-file reader. Never remove a resource from a sealed Session.
      for (const auto& [task, producer] : resources._producers)
      {
        (void)task;
        remove_unpublished_resource(producer._paths._log);
        remove_unpublished_resource(producer._paths._owner);
      }
      for (const auto& [queue, options] : resources._queues)
      {
        (void)queue;
        remove_unpublished_resource(options._connectionPath);
      }
      for (const auto& [source, options] : resources._sources)
      {
        (void)source;
        remove_unpublished_resource(options._progressPath);
      }
      for (const auto& [task, producer] : resources._producers)
      {
        (void)task;
        runtime_value(recorded::ProducerLog::create(producer._paths, producer._options));
      }
      for (const auto& [source, options] : resources._sources)
      {
        (void)source;
        runtime_value(recorded::create_recorded_source(options));
      }
    }
  } // namespace

  void runtime_require_unsealed(RuntimeAccess& access)
  {
    if (seal_revision(access) != 0)
    {
      runtime_fail(ErrorCode::InvalidState, "registry.seal", "Complete registration and activation before opening messaging endpoints or issuing publication IDs");
    }
  }

  std::shared_ptr<const RecordedSessionResources> runtime_recorded_resources(RuntimeAccess& access, TaskClaim actor)
  {
    const auto sealed = seal_revision(access);
    if (sealed == 0 && (actor._task == TaskId::Invalid || actor._session == SessionId{} || actor._incarnation == 0))
    {
      runtime_fail(ErrorCode::InvalidState, "registry.seal", "This operation requires an already sealed messaging catalog");
    }
    if (const auto& cached = access._session->_recordedResources; cached && sealed != 0)
    {
      if (cached->_catalog->_revision != sealed)
      {
        runtime_fail(ErrorCode::IoError, "registry.seal", "Cached catalog differs from its committed seal");
      }
      return cached;
    }
    const auto session = runtime_session_definition(access);
    const auto tasks = runtime_tasks(access);
    const auto fields = runtime_fields(access, tasks);
    const auto schemas = runtime_schemas(access, fields, tasks);
    const auto topology = runtime_topology(access);
    auto resources = std::make_shared<RecordedSessionResources>();
    const auto newCatalog = std::make_shared<RegistrySnapshot>();
    auto& catalog = *newCatalog;
    resources->_catalog = newCatalog;
    catalog._revision = access._snapshot._revision;
    catalog._currentRevision = access._snapshot._revision;
    for (const auto& task : tasks)
    {
      const auto& definition = task._definition;
      catalog._tasks.push_back({definition._id, definition._descriptor, definition._registration});
    }
    for (const auto& field : fields)
    {
      catalog._fields.push_back({field._definition._descriptor, field._definition._registration});
    }
    for (const auto& schema : schemas)
    {
      catalog._messages.push_back({schema._definition._descriptor, schema._definition._registration});
    }
    for (const auto& queue : topology._queues)
    {
      const auto& definition = queue._definition;
      if (definition._state != EntityState::Active)
      {
        runtime_fail(ErrorCode::NotActive, "queue.state", "Every registered Queue must be activated before sealing the catalog");
      }
      if (definition._descriptor._delivery != DeliveryPolicy::RecoverFromLog &&
          definition._descriptor._delivery != DeliveryPolicy::AllowLoss &&
          definition._descriptor._delivery != DeliveryPolicy::Ephemeral)
      {
        runtime_fail(ErrorCode::UnsupportedPolicy, "queue.delivery", "Unknown public Queue delivery policy");
      }
      catalog._queues.push_back({definition._id, definition._descriptor, definition._registration, definition._state});
    }
    for (const auto& source : topology._sources)
    {
      const auto& definition = source._definition;
      if (!definition._descriptor._selection || !supports_source_selection(*definition._descriptor._selection) ||
          !definition._descriptor._wait || !supports_source_wait(*definition._descriptor._wait))
      {
        runtime_fail(ErrorCode::UnsupportedPolicy, "source_set.policy", "Unsupported public Source selection or wait policy");
      }
      catalog._sources.push_back({definition._id, definition._descriptor, definition._registration,
                                 definition._state, definition._members});
    }
    for (const auto& publishing : topology._publishing)
    {
      const auto& definition = publishing._definition;
      catalog._publishing.push_back({definition._id, definition._descriptor, definition._registration,
                                    definition._state, definition._topologyRevision});
    }
    if (!catalog._queues.empty() && schemas.empty())
    {
      runtime_fail(ErrorCode::InvalidState, "message.schema", "Declare an admitted schema before opening messaging endpoints");
    }
    auto fixedPayloadLimit = session._options._producerLogBytes;
    const auto& directory = access._session->_directory;
    const auto& configuration = access._session->_controller->configuration();
    if (std::ranges::any_of(catalog._fields, [](const auto& field)
        {
          return pool_field_kind(field._descriptor._logical._kind);
        }))
    {
      resources->_textPools.emplace(runtime_value(TextPoolAccess::open(directory, configuration._session,
                                                                        configuration._limits, false)));
    }
    for (const auto& task : catalog._tasks)
    {
      const auto outgoing_ephemeral = std::ranges::any_of(catalog._queues, [&](const auto& entry)
      {
        return entry._descriptor._producer == task._id && entry._descriptor._delivery == DeliveryPolicy::Ephemeral;
      });
      if (outgoing_ephemeral)
      {
        const auto outgoing_recorded = std::ranges::any_of(catalog._queues, [&](const auto& entry)
        {
          return entry._descriptor._producer == task._id && entry._descriptor._delivery != DeliveryPolicy::Ephemeral;
        });
        if (outgoing_recorded)
        {
          runtime_fail(ErrorCode::UnsupportedPolicy, "task.producer", "Use separate producer Tasks for recorded and ephemeral Queues");
        }
        if (task._descriptor._producerLogSegmentBytes)
        {
          runtime_fail(ErrorCode::UnsupportedPolicy, "task.producer_log_segment_bytes",
                       "A segmented producer requires recorded Queues");
        }
        continue;
      }
      RecordedProducerResources producer;
      const auto id = static_cast<std::uint16_t>(task._id);
      producer._paths = {resource_path(directory, "producer-", id, ".messages.ang"),
                         resource_path(directory, "producer-", id, ".owner.ang")};
      const auto limits = runtime_value(mapped::task_producer_log_limits(task._descriptor, session._options, ErrorCode::IoError));
      producer._options._header = {configuration._session, task._id, catalog._revision,
          limits._bytes, limits._publications, configuration._liveAbiProfile};
      for (const auto& queue : catalog._queues)
      {
        if (queue._descriptor._producer == task._id)
        {
          producer._options._queues.push_back(queue._id);
        }
      }
      std::vector<recorded::ProducerPublishingBinding> publishingSets;
      for (const auto& set : catalog._publishing)
      {
        if (set._descriptor._owner == task._id && set._state == EntityState::Active)
        {
          if (limits._diskLimited)
          {
            runtime_fail(ErrorCode::UnsupportedPolicy, "task.producer_log_disk_limited",
                         "Disk-limited producers do not support active Publishing sets");
          }
          const auto acceptance = set._descriptor._acceptance.value_or(AcceptancePolicy::AllDestinations);
          publishingSets.push_back({set._id, set._topologyRevision, set._descriptor._destinations, acceptance});
          if (acceptance == AcceptancePolicy::Partial)
          {
            producer._options._header._requiredFeatures |=
                recorded::partial_publishing_log_feature | recorded::publishing_retry_log_feature;
          }
        }
      }
      if (!publishingSets.empty())
      {
        producer._options._header._requiredFeatures |= recorded::publishing_log_feature;
        producer._options._publishingSets =
            std::make_shared<const std::vector<recorded::ProducerPublishingBinding>>(std::move(publishingSets));
      }
      if (producer._options._queues.empty())
      {
        // No Queue can be added after sealing. ID-only Tasks need the same
        // ownership/issuance protocol, but reserve no unused message capacity.
        producer._options._header._fileBytes = recorded::producer_header_bytes + recorded::minimum_publication_bytes;
        producer._options._header._publicationCapacity = 1;
      }
      else
      {
        fixedPayloadLimit = std::max(fixedPayloadLimit, limits._diskLimited ? limits._segmentBytes : limits._bytes);
        if (limits._segmentBytes != 0)
        {
          producer._options._header._segmentBytes = limits._segmentBytes;
          producer._options._header._requiredFeatures |= recorded::segmented_log_feature;
        }
        if (limits._diskLimited)
        {
          producer._options._header._requiredFeatures |= recorded::disk_limited_log_feature;
        }
      }
      resources->_producers.emplace(task._id, std::move(producer));
    }

    // The shared catalog admits schemas for all producers. A specific append
    // still has to fit its own producer's byte and record reservation.
    auto bindings = std::make_shared<std::vector<PayloadBinding>>();
    bindings->reserve(schemas.size());
    bool hasBoundedBytes{};
    for (const auto& schema : schemas)
    {
      const auto id = schema._definition._descriptor._schema;
      auto binding = runtime_value(PayloadBinding::from_snapshot(catalog, id, schema._reference, fixedPayloadLimit,
                                                                  resources->_textPools));
      hasBoundedBytes |= binding._profile == PayloadProfile::BoundedBytes;
      bindings->push_back(std::move(binding));
    }
    std::ranges::sort(*bindings, {}, [](const auto& binding) { return schema_key(binding._schema); });
    resources->_payloadBindings = std::move(bindings);

    for (auto& [id, producer] : resources->_producers)
    {
      (void)id;
      if (!producer._options._queues.empty())
      {
        producer._options._payloadBindings = resources->_payloadBindings;
        if (hasBoundedBytes)
        {
          producer._options._header._requiredFeatures |= recorded::bounded_bytes_log_feature;
        }
      }
      (void)runtime_value(recorded::encode_producer_header(producer._options._header));
    }
    for (const auto& queue : catalog._queues)
    {
      const auto source = std::find_if(catalog._sources.begin(), catalog._sources.end(), [&](const auto& entry)
      {
        return entry._id == queue._descriptor._sourceSet;
      });
      if (source == catalog._sources.end() || source->_state != EntityState::Active ||
          std::find(source->_members.begin(), source->_members.end(), queue._id) == source->_members.end())
      {
        runtime_fail(ErrorCode::InvalidState, "queue.source_set", "Active Queue requires its exact Active Source membership");
      }
      const auto capacity = *queue._descriptor._ringCapacity;
      if (queue._descriptor._delivery == DeliveryPolicy::Ephemeral)
      {
        if (source->_members.size() != 1 || source->_descriptor._acknowledgment != AcknowledgmentMode::None ||
            source->_descriptor._wait != WaitPolicy::Spin || source->_descriptor._selection != SelectionPolicy::Strict)
        {
          runtime_fail(ErrorCode::UnsupportedPolicy, "source.policy",
                       "An ephemeral Source requires one Queue, None acknowledgment, Spin wait, and Strict selection");
        }
        const auto payloadBytes = queue._descriptor._ephemeralPayloadBytes.value_or(0);
        if (!ephemeral_region_bytes(capacity, payloadBytes))
        {
          runtime_fail(ErrorCode::InvalidConfiguration, "queue.ephemeral_payload_bytes",
                       "Ephemeral Queue geometry exceeds the shared-memory limit");
        }
        resources->_ephemeralQueues.emplace(queue._id, EphemeralQueueResources{
            queue._id, source->_id, queue._descriptor._producer, source->_descriptor._owner, capacity, payloadBytes});
        resources->_ephemeralSources.emplace(source->_id, queue._id);
        continue;
      }
      const auto& producer = resources->_producers.at(queue._descriptor._producer);
      const auto acknowledged = source->_descriptor._acknowledgment.value_or(AcknowledgmentMode::Required) == AcknowledgmentMode::Required;
      if (recorded::disk_limited_log(producer._options._header) &&
          (queue._descriptor._delivery != DeliveryPolicy::RecoverFromLog || acknowledged))
      {
        runtime_fail(ErrorCode::UnsupportedPolicy, "queue.producer",
                     "A disk-limited producer requires reliable recorded Queues and None acknowledgment");
      }
      if (capacity == 0 || capacity > 65536 || capacity > producer._options._header._publicationCapacity)
      {
        runtime_fail(ErrorCode::InvalidConfiguration, "queue.ring_capacity", "Queue credit exceeds the recorded connection reservation");
      }
      recorded::RecordedQueueOptions options;
      options._producerPaths = producer._paths;
      options._log = producer._options;
      options._queue = queue._id;
      options._source = source->_id;
      options._consumer = source->_descriptor._owner;
      options._catalog = resources->_catalog;
      options._capacity = capacity;
      options._priority = queue._descriptor._priority;
      options._delivery = *queue._descriptor._delivery;
      options._wait = *source->_descriptor._wait;
      options._topologyRevision = queue._registration._revision;
      options._acknowledged = acknowledged;
      const auto id = static_cast<std::uint16_t>(queue._id);
      options._connectionPath = resource_path(directory, "queue-", id, ".transport.ang");
      options._progressPath = resource_path(directory, "source-",
          static_cast<std::uint16_t>(source->_id), ".progress.ang");
      resources->_queues.emplace(queue._id, std::move(options));
    }
    std::uint64_t reservedBytes{};
    const auto account = [&](std::uint64_t bytes)
    {
      const auto sum = checked_add(reservedBytes, bytes);
      if (!sum || !fits_host_size(*sum))
      {
        runtime_fail(ErrorCode::CapacityExceeded, "session.recording_reservation",
            "Aggregate producer, connection and Source reservation exceeds host address capacity");
      }
      reservedBytes = *sum;
    };
    for (const auto& [id, producer] : resources->_producers)
    {
      (void)id;
      const auto& header = producer._options._header;
      if (recorded::disk_limited_log(header))
      {
        // Only the control file is reserved at setup. Segment windows are
        // mapped on demand under the producer's configured quantum.
        account(recorded::producer_header_bytes);
      }
      else
      {
        account(header._fileBytes);
      }
      account(4096); // Conservative owner/control-file allowance.
    }
    for (const auto& [id, queue] : resources->_queues)
    {
      (void)id;
      account(runtime_value(recorded::recorded_connection_bytes(queue)));
    }
    for (const auto& source : catalog._sources)
    {
      if (source._members.empty() || resources->_ephemeralSources.contains(source._id))
      {
        continue;
      }
      recorded::RecordedSourceOptions options;
      options._selection = source._descriptor._selection.value_or(session._options._defaults._selection);
      options._progressPath = resource_path(directory, "source-",
          static_cast<std::uint16_t>(source._id), ".progress.ang");
      for (const auto queue : source._members)
      {
        const auto found = resources->_queues.find(queue);
        if (found == resources->_queues.end() || found->second._source != source._id)
        {
          runtime_fail(ErrorCode::InvalidState, "source.members", "Source membership lacks its admitted Queue");
        }
        options._inputs.push_back(found->second);
      }
      // This immutable setup list is normalized once, never rebuilt on receive.
      std::sort(options._inputs.begin(), options._inputs.end(), [](const auto& left, const auto& right)
      {
        return left._queue < right._queue;
      });
      recorded::ProgressOptions preflight;
      preflight._path = options._progressPath;
      preflight._session = configuration._session;
      preflight._consumer = source._descriptor._owner;
      preflight._source = source._id;
      preflight._liveAbiProfile = configuration._liveAbiProfile;
      preflight._selection = options._selection;
      preflight._acknowledged = options._inputs.front()._acknowledged;
      preflight._effectiveSeed = source._descriptor._randomSeed.value_or(0);
      preflight._topologyRevision = catalog._revision;
      for (const auto& input : options._inputs)
      {
        recorded::ProgressBinding binding;
        binding._queue = input._queue;
        binding._producer = input._log._header._producer;
        binding._connectionGeneration = input._generation;
        binding._publicationCapacity = input._log._header._publicationCapacity;
        binding._priority = input._priority;
        binding._delivery = input._delivery;
        preflight._bindings.push_back(binding);
      }
      // Geometry is independent of inodes, which are bound during bootstrap.
      // Preflight every Source before creating even the first unpublished log.
      account(runtime_value(recorded::progress_layout(preflight))._fileBytes);
      resources->_sources.emplace(source._id, std::move(options));
    }
    if (sealed == 0)
    {
      bootstrap_resources(*resources);
      mapped::TransactionPlan seal;
      seal._base = access._snapshot;
      seal._kind = mapped::JournalKind::FixedState;
      seal._actor = actor._task;
      seal._actorIncarnation = actor._incarnation;
      seal._newRevision = access._snapshot._revision;
      const std::array words{access._snapshot._revision};
      seal._commands.push_back(runtime_write_words(mapped::catalog_seal_offset, words));
      runtime_value(access.execute(seal));
    }
    // Access to this shared Session cache remains under the administrative gate;
    // established Task/endpoint handles retain their own immutable shared owner.
    access._session->_recordedResources = resources;
    return resources;
  }
} // namespace angaria::detail

namespace angaria
{
  Result<RecordedProducerStatus> Session::recorded_producer_status(TaskId producer, ResourceScanLimits limits) const
  {
    try
    {
      using namespace detail;
      if (producer == TaskId::Invalid || limits._maxBytes < recorded::producer_header_bytes || limits._maxRecords == 0)
      {
        runtime_fail(ErrorCode::InvalidArgument, "producer.status",
                     "A producer ID and scan limits permitting a complete control header and a record are required");
      }
      std::shared_ptr<const RecordedSessionResources> resources;
      {
        RuntimeAccess access(_state);
        resources = runtime_recorded_resources(access, TaskClaim{});
      }
      const auto found = resources->_producers.find(producer);
      if (found == resources->_producers.end() || found->second._options._queues.empty())
      {
        if (std::ranges::none_of(resources->_catalog->_tasks, [producer](const auto& task)
            {
              return task._id == producer;
            }))
        {
          runtime_fail(ErrorCode::NotFound, "producer.status", "Task is absent from the sealed catalog");
        }
        if (std::ranges::any_of(resources->_ephemeralQueues, [producer](const auto& queue)
            {
              return queue.second._producer == producer;
            }))
        {
          runtime_fail(ErrorCode::HistoryUnavailable, "producer.status", "Ephemeral Queue payload history is unavailable");
        }
        runtime_fail(ErrorCode::NotActive, "producer.status", "Task has no outgoing recorded Queue");
      }
      const auto& binding = found->second;
      // Administrative coordination ends before the log scan. The reader
      // keeps only a read-only mapping and the shared retention guard.
      auto reader = runtime_value(recorded::ProducerLogReader::open(binding._paths._log, binding._options, true,
          recorded::ProducerScanBounds{limits._maxBytes, limits._maxRecords}));
      return reader.resource_status();
    }
    catch (...)
    {
      return detail::runtime_caught_error();
    }
  }
} // namespace angaria
