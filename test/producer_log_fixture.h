#pragma once

// Private prepared-storage fixtures shared by correctness, crash and cost tests.
// They intentionally supply opaque schema/catalog identities; public Registry
// validation and runnable application configuration belong to later admission.
#include "native_atomic.h"
#include "producer_log.h"
#include "result_helpers.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>

#include <unistd.h>

namespace angaria::test_support
{
  class ProducerLogDirectory
  {
  public:
    ProducerLogDirectory()
    {
      auto pattern = (std::filesystem::temp_directory_path() / "angaria-producer-log-XXXXXX").string();
      const auto directory = ::mkdtemp(pattern.data());
      if (!directory)
      {
        throw std::runtime_error("Cannot create private producer-log test directory");
      }
      _path = directory;
    }

    ~ProducerLogDirectory()
    {
      std::error_code ignored;
      std::filesystem::remove_all(_path, ignored);
    }

    ProducerLogDirectory(const ProducerLogDirectory&) = delete;
    ProducerLogDirectory& operator=(const ProducerLogDirectory&) = delete;

    const std::filesystem::path& path() const noexcept
    {
      return _path;
    }

  private:
    std::filesystem::path _path;
  };

  inline detail::recorded::ProducerLogPaths producer_log_paths(const std::filesystem::path& directory,
                                                              const std::string& tag = "producer")
  {
    return {directory / (tag + ".log"), directory / (tag + ".owner")};
  }

  inline detail::recorded::ProducerLogOptions producer_log_options(std::uint64_t fileBytes = 1048576,
                                                                  std::uint64_t capacity = 1024)
  {
    detail::recorded::ProducerLogOptions options;
    options._header._session = {0x0102030405060708, 0x1112131415161718};
    options._header._producer = TaskId{3};
    options._header._catalogRevision = 1;
    options._header._fileBytes = fileBytes;
    options._header._publicationCapacity = capacity;
    options._header._liveAbiProfile = require_value(detail::mapped::qualify_native_profile())._liveAbiProfile;
    options._queues = {QueueId{4}, QueueId{5}};
    return options;
  }

  inline detail::recorded::ProducerLogOptions segmented_producer_log_options(
      std::uint64_t fileBytes = 4096 + 3 * 8192, std::uint64_t capacity = 64)
  {
    auto options = producer_log_options(fileBytes, capacity);
    options._header._requiredFeatures |= detail::recorded::segmented_log_feature;
    options._header._segmentBytes = 8192;
    return options;
  }

  inline detail::recorded::ProducerLogOptions disk_limited_producer_log_options()
  {
    namespace recorded = detail::recorded;
    auto options = segmented_producer_log_options(recorded::disk_log_file_bytes, recorded::disk_log_publication_capacity);
    options._header._requiredFeatures |= recorded::disk_limited_log_feature;
    return options;
  }

  inline detail::recorded::ProducerLogOptions retained_producer_log_options()
  {
    auto options = disk_limited_producer_log_options();
    options._queues.resize(1);
    return options;
  }

  inline detail::recorded::ProducerAppendRequest producer_append_request(
      PublicationId publication, std::span<const std::byte> payload, QueueId queue = QueueId{4},
      UtcTimestamp publishedAt = UtcTimestamp{std::chrono::nanoseconds{-7}})
  {
    MessageHeader header;
    header._schema = {MessageType{1}, 1};
    header._format = PayloadFormat::Binary;
    header._payloadBytes = payload.size();
    header._flags = 0xa55a33ccu;
    detail::recorded::ProducerAppendRequest request;
    request._publication = publication;
    request._queue = queue;
    request._message = MessageView{header, payload};
    request._schemaReference = 4096;
    request._topologyRevision = 9;
    request._publishedAt = publishedAt;
    return request;
  }

  inline detail::recorded::ProducerPublishingAppendRequest producer_publishing_append_request(
      PublicationId publication, std::span<const std::byte> payload, PublishingQueueSetId publishing,
      std::span<const QueueId> destinations,
      UtcTimestamp publishedAt = UtcTimestamp{std::chrono::nanoseconds{-7}})
  {
    const auto direct = producer_append_request(publication, payload, QueueId{4}, publishedAt);
    detail::recorded::ProducerPublishingAppendRequest request;
    request._publication = publication;
    request._publishingSet = publishing;
    request._destinations = destinations;
    request._message = direct._message;
    request._schemaReference = direct._schemaReference;
    request._topologyRevision = direct._topologyRevision;
    request._publishedAt = publishedAt;
    return request;
  }

  inline void enable_producer_publishing(detail::recorded::ProducerLogOptions& options,
      PublishingQueueSetId publishing, std::span<const QueueId> destinations, std::uint64_t topologyRevision = 9,
      AcceptancePolicy acceptance = AcceptancePolicy::AllDestinations)
  {
    options._header._requiredFeatures |= detail::recorded::publishing_log_feature;
    if (acceptance == AcceptancePolicy::Partial)
    {
      options._header._requiredFeatures |= detail::recorded::partial_publishing_log_feature;
    }
    const auto previous = options.publishing_sets();
    auto bindings = std::make_shared<std::vector<detail::recorded::ProducerPublishingBinding>>(previous.begin(), previous.end());
    bindings->push_back({publishing, topologyRevision, {destinations.begin(), destinations.end()}, acceptance});
    options._publishingSets = std::move(bindings);
  }
} // namespace angaria::test_support
