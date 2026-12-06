#pragma once

#include "angaria/descriptors.h"
#include "angaria/results.h"
#include "mapped_superblock.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace angaria::detail::mapped
{
  inline constexpr std::size_t task_definition_fixed_bytes = 96;

  // Owning process-local values. Bodies use the explicit format-2 layout, not
  // these C++ objects. The stored directory is the original diagnostic path.
  struct SessionDefinition
  {
    SessionMetadata _metadata;
    SessionOptions _options;
    std::uint64_t _policyFeatures{};
  };

  struct TaskDefinition
  {
    TaskId _id{};
    TaskDescriptor _descriptor;
    RegistrationMetadata _registration;
  };

  struct ProducerLogLimits
  {
    std::uint64_t _bytes{};
    std::uint64_t _publications{};
    std::uint64_t _segmentBytes{};
    bool _diskLimited{};
  };

  Result<std::vector<std::byte>> encode_session_definition(const SessionDefinition& definition,
                                                           std::uint64_t recordOffset);
  Result<SessionDefinition> decode_session_definition(std::span<const std::byte> immutableBody,
                                                       std::uint64_t recordOffset,
                                                       const SuperblockConfiguration& configuration);
  Result<std::vector<std::byte>> encode_task_definition(const TaskDefinition& definition,
                                                        std::uint64_t recordOffset);
  // Shared programmatic/configuration preflight without serializing or copying
  // descriptor strings. Parent existence and actor ownership belong to runtime.
  OperationResult validate_task_descriptor(const TaskDescriptor& descriptor);
  bool valid_producer_log_limits(ProducerLogLimits limits) noexcept;
  Result<ProducerLogLimits> task_producer_log_limits(const TaskDescriptor& descriptor,
                                                     const SessionOptions& defaults, ErrorCode code);
  OperationResult validate_metadata_text(std::string_view text, bool required, bool noNull,
                                         const char* path, ErrorCode code = ErrorCode::InvalidArgument);
  Result<TaskDefinition> decode_task_definition(std::span<const std::byte> immutableBody,
                                                 std::uint64_t recordOffset);
} // namespace angaria::detail::mapped
