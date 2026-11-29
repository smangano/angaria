#include "recorded_progress.h"

#include "angaria/detail/byte_operations.h"
#include "angaria/detail/checked_arithmetic.h"
#include "angaria/detail/error_support.h"
#include "angaria/detail/wire_codes.h"
#include "fair_budget.h"
#include "native_atomic.h"
#include "performance_diagnostics.h"
#include "source_selection_policy.h"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstring>
#include <limits>
#include <new>
#include <span>
#include <string_view>
#include <thread>
#include <utility>

namespace angaria::detail::recorded
{
  namespace
  {
    constexpr std::string_view progress_magic = "ANGAPROG";
    constexpr std::uint16_t progress_format_major = 2;
    constexpr std::uint16_t progress_synchronization = 2;
    using HeaderBytes = std::array<std::byte, progress_header_bytes>;
    using BindingBytes = std::array<std::byte, progress_binding_bytes>;
    using ImageBytes = std::array<std::byte, progress_image_bytes>;
    using ReceiptBytes = std::array<std::byte, progress_receipt_bytes>;
    constexpr std::size_t image_source_offset = 64;
    constexpr std::size_t image_input_offset = 192;
    constexpr std::size_t image_group_offset = 320;
    constexpr std::size_t image_receipt_offset = 336;

    template <typename T>
    T value(Result<T> result)
    {
      return value_or_throw<CodecFailure>(std::move(result));
    }

    void require(bool condition, ErrorCode code, std::string_view message)
    {
      codec_require(condition, code, "recorded_progress", message);
    }

    template <typename T, typename Function>
    Result<T> protect(Function&& operation)
    {
      try
      {
        return operation();
      }
      catch (const CodecFailure& failure)
      {
        return failure._error;
      }
      catch (const std::bad_alloc&)
      {
        return Error{ErrorCode::CapacityExceeded, "Cannot allocate Source progress owner", "recorded_progress"};
      }
      catch (...)
      {
        return Error{ErrorCode::IoError, "Source progress operation did not return normally", "recorded_progress"};
      }
    }

    std::uint64_t add(std::uint64_t left, std::uint64_t right)
    {
      const auto result = checked_add(left, right);
      require(result && *result <= mapped::max_log_bytes, ErrorCode::CapacityExceeded, "Source progress reservation overflows");
      return *result;
    }

    std::uint64_t multiply(std::uint64_t left, std::uint64_t right)
    {
      const auto result = checked_multiply(left, right);
      require(result && *result <= mapped::max_log_bytes, ErrorCode::CapacityExceeded, "Source progress reservation overflows");
      return *result;
    }

    std::uint64_t align(std::uint64_t offset, std::uint64_t boundary)
    {
      const auto result = checked_align(offset, boundary);
      require(result && *result <= mapped::max_log_bytes, ErrorCode::CapacityExceeded, "Source progress alignment overflows");
      return *result;
    }

    std::uint16_t selection_word(SelectionPolicy selection)
    {
      require(supports_source_selection(selection), ErrorCode::UnsupportedPolicy, "Unsupported Source progress selection policy");
      return *wire::encode(selection, wire::selection_policies);
    }

    ProgressLayout checked_layout(const ProgressOptions& options)
    {
      require(!options._path.empty() && options._session != SessionId{} && options._consumer != TaskId::Invalid &&
                  options._source != SourceQueueSetId::Invalid && !options._bindings.empty() &&
                  options._bindings.size() <= std::numeric_limits<std::uint16_t>::max(),
              ErrorCode::InvalidArgument, "Invalid Source progress context or membership count");
      (void)selection_word(options._selection);
      require(options._selection == SelectionPolicy::WeightedRandom || options._effectiveSeed == 0,
              ErrorCode::InvalidArgument, "Only WeightedRandom progress has an effective seed");
      // Each admitted ready subset fits in a uint64_t weight sum by construction.
      static_assert(std::numeric_limits<std::uint16_t>::max() <=
                    std::numeric_limits<std::uint64_t>::max() / std::numeric_limits<std::uint8_t>::max());
      ProgressLayout layout;
      std::array<bool, 256> priorities{};
      QueueId previous{};
      for (const auto& binding : options._bindings)
      {
        require(binding._queue != QueueId::Invalid && binding._producer != TaskId::Invalid &&
                    binding._queue > previous && binding._connectionGeneration != 0 && binding._publicationCapacity != 0,
                ErrorCode::InvalidArgument, "Source inputs must be ordered unique Queues with bounded reservations");
        require(valid_source_priority(options._selection, binding._priority), ErrorCode::InvalidArgument,
                "Source input priority is invalid for its selection policy");
        previous = binding._queue;
        priorities[binding._priority] = true;
      }
      if (uses_ranked_source_selection(options._selection))
      {
        for (std::size_t priority = priorities.size(); priority != 0; --priority)
        {
          if (priorities[priority - 1])
          {
            layout._groupPriorities.push_back(static_cast<std::uint8_t>(priority - 1));
          }
        }
      }
      const auto count = static_cast<std::uint64_t>(options._bindings.size());
      layout._sourceOffset = add(layout._membershipOffset, multiply(count, progress_binding_bytes));
      layout._inputsOffset = add(layout._sourceOffset, progress_state_bytes);
      layout._groupsOffset = add(layout._inputsOffset, multiply(count, progress_input_bytes));
      layout._imagesOffset = align(add(layout._groupsOffset,
          multiply(layout._groupPriorities.size(), progress_group_bytes)), 64);
      layout._receiptsOffset = align(add(layout._imagesOffset, 2 * progress_image_bytes), progress_control_bytes);
      layout._fileBytes = layout._receiptsOffset;
      layout._receiptOffsets.reserve(options._bindings.size());
      for (const auto& binding : options._bindings)
      {
        layout._receiptOffsets.push_back(options._acknowledged ? layout._fileBytes : 0);
        if (options._acknowledged)
        {
          layout._fileBytes = add(layout._fileBytes, multiply(binding._publicationCapacity, progress_receipt_bytes));
        }
      }
      require(fits_host_size(layout._fileBytes), ErrorCode::CapacityExceeded, "Source progress exceeds host mapping capacity");
      return layout;
    }

    void validate_identities(const ProgressOptions& options)
    {
      require(value(mapped::qualify_native_profile())._liveAbiProfile == options._liveAbiProfile,
              ErrorCode::UnsupportedPolicy, "Unsupported Source progress native profile");
      for (std::size_t index = 0; index != options._bindings.size(); ++index)
      {
        const auto& binding = options._bindings[index];
        require(binding._connectionIdentity._inode != 0 && binding._producerIdentity._inode != 0 &&
                    binding._connectionIdentity != binding._producerIdentity,
                ErrorCode::InvalidArgument, "Source binding requires distinct actual connection and producer inodes");
        for (std::size_t previous = 0; previous != index; ++previous)
        {
          const auto& other = options._bindings[previous];
          require(binding._connectionIdentity != other._connectionIdentity &&
                      binding._connectionIdentity != other._producerIdentity &&
                      binding._producerIdentity != other._connectionIdentity,
                  ErrorCode::ConfigurationMismatch, "Source input resources alias another binding");
          require((binding._producer == other._producer) == (binding._producerIdentity == other._producerIdentity) &&
                      (binding._producer != other._producer || binding._publicationCapacity == other._publicationCapacity),
                  ErrorCode::ConfigurationMismatch, "Shared producer identity or capacity differs between Source inputs");
        }
      }
    }

    std::uint64_t group_index(const ProgressOptions& options, const ProgressLayout& layout, std::size_t input)
    {
      if (!uses_ranked_source_selection(options._selection))
      {
        return progress_no_index;
      }
      const auto priority = options._bindings[input]._priority;
      const auto found = std::find(layout._groupPriorities.begin(), layout._groupPriorities.end(), priority);
      return static_cast<std::uint64_t>(found - layout._groupPriorities.begin());
    }

    std::uint64_t index_word(std::uint64_t index)
    {
      return index == progress_no_index ? 0 : index + 1;
    }

    std::uint64_t read_index(std::span<const std::byte> bytes, std::size_t offset, std::size_t count)
    {
      const auto word = read_unsigned_le<std::uint64_t>(bytes, offset);
      require(word <= count, ErrorCode::IoError, "Source progress index is outside its membership");
      return word == 0 ? progress_no_index : word - 1;
    }

    HeaderBytes header_bytes(const ProgressOptions& options, const ProgressLayout& layout, mapped::FileIdentity identity)
    {
      HeaderBytes bytes{};
      for (std::size_t index = 0; index != progress_magic.size(); ++index)
      {
        bytes[index] = static_cast<std::byte>(static_cast<unsigned char>(progress_magic[index]));
      }
      write_unsigned_le<std::uint16_t>(bytes, 8, progress_format_major);
      write_unsigned_le<std::uint32_t>(bytes, 12, progress_control_bytes);
      write_unsigned_le<std::uint64_t>(bytes, 16, options._session._high);
      write_unsigned_le<std::uint64_t>(bytes, 24, options._session._low);
      write_unsigned_le<std::uint16_t>(bytes, 32, static_cast<std::uint16_t>(options._consumer));
      write_unsigned_le<std::uint16_t>(bytes, 34, static_cast<std::uint16_t>(options._source));
      write_unsigned_le<std::uint16_t>(bytes, 36, selection_word(options._selection));
      write_unsigned_le<std::uint16_t>(bytes, 38, options._acknowledged ? 1 : 0);
      write_unsigned_le<std::uint64_t>(bytes, 40, options._bindings.size());
      write_unsigned_le<std::uint64_t>(bytes, 48, layout._groupPriorities.size());
      write_unsigned_le<std::uint64_t>(bytes, 56, identity._device);
      write_unsigned_le<std::uint64_t>(bytes, 64, identity._inode);
      write_unsigned_le<std::uint64_t>(bytes, 72, layout._fileBytes);
      write_unsigned_le<std::uint64_t>(bytes, 80, layout._membershipOffset);
      write_unsigned_le<std::uint64_t>(bytes, 88, layout._sourceOffset);
      write_unsigned_le<std::uint64_t>(bytes, 96, layout._inputsOffset);
      write_unsigned_le<std::uint64_t>(bytes, 104, layout._groupsOffset);
      write_unsigned_le<std::uint64_t>(bytes, 112, layout._imagesOffset);
      write_unsigned_le<std::uint64_t>(bytes, 120, layout._receiptsOffset);
      write_unsigned_le<std::uint32_t>(bytes, 128, options._liveAbiProfile);
      write_unsigned_le<std::uint16_t>(bytes, 132, progress_synchronization);
      write_unsigned_le<std::uint16_t>(bytes, 134, 8);
      write_unsigned_le<std::uint64_t>(bytes, 136, options._acknowledged ? 3 : 1);
      write_unsigned_le<std::uint64_t>(bytes, 144, (layout._fileBytes - layout._receiptsOffset) / progress_receipt_bytes);
      write_unsigned_le<std::uint64_t>(bytes, 152, options._effectiveSeed);
      write_unsigned_le<std::uint64_t>(bytes, 160, options._topologyRevision);
      return bytes;
    }

    BindingBytes binding_bytes(const ProgressOptions& options, const ProgressLayout& layout, std::size_t index)
    {
      const auto& binding = options._bindings[index];
      BindingBytes bytes{};
      write_unsigned_le<std::uint16_t>(bytes, 0, static_cast<std::uint16_t>(binding._queue));
      write_unsigned_le<std::uint16_t>(bytes, 2, static_cast<std::uint16_t>(binding._producer));
      bytes[4] = static_cast<std::byte>(binding._priority);
      write_unsigned_le<std::uint64_t>(bytes, 8, binding._connectionGeneration);
      write_unsigned_le<std::uint64_t>(bytes, 16, binding._connectionIdentity._device);
      write_unsigned_le<std::uint64_t>(bytes, 24, binding._connectionIdentity._inode);
      write_unsigned_le<std::uint64_t>(bytes, 32, binding._producerIdentity._device);
      write_unsigned_le<std::uint64_t>(bytes, 40, binding._producerIdentity._inode);
      write_unsigned_le<std::uint64_t>(bytes, 48, binding._publicationCapacity);
      write_unsigned_le<std::uint64_t>(bytes, 56, layout._receiptOffsets[index]);
      write_unsigned_le<std::uint64_t>(bytes, 64, index_word(group_index(options, layout, index)));
      return bytes;
    }

    std::uint64_t time_word(const std::optional<UtcTimestamp>& time)
    {
      return time ? std::bit_cast<std::uint64_t>(time->time_since_epoch().count()) : 0;
    }

    std::optional<UtcTimestamp> read_time(std::span<const std::byte> bytes, std::size_t offset, bool present)
    {
      const auto word = read_unsigned_le<std::uint64_t>(bytes, offset);
      require(present || word == 0, ErrorCode::IoError, "Absent progress time has nonzero bytes");
      return present ? std::optional{UtcTimestamp{std::chrono::nanoseconds{std::bit_cast<std::int64_t>(word)}}} : std::nullopt;
    }

    void validate_source(const ProgressState& source, const ProgressOptions& options, ErrorCode code)
    {
      require(source._pendingGapInput == progress_no_index && source._pendingGapEntry == 0 &&
                  source._reservedGenerations == 0,
              code, "Source progress contains unsupported gap state");
      const bool fairAttached = options._acknowledged && options._selection == SelectionPolicy::Fair &&
          source._actorIncarnation != 0;
      require((source._fairRound != 0) == fairAttached, code, "Source round differs from its policy or attachment state");
      const bool randomAttached = options._acknowledged && options._selection == SelectionPolicy::WeightedRandom &&
          source._actorIncarnation != 0;
      if (!randomAttached || options._bindings.size() == 1)
      {
        require(source._randomState == (randomAttached ? options._effectiveSeed : 0),
                code, "Source PRNG state differs from its selection policy or attachment state");
      }
      require(source._roundRobinCursor == progress_no_index ||
                  (options._acknowledged && options._selection == SelectionPolicy::RoundRobin &&
                   source._roundRobinCursor < options._bindings.size()),
              code, "Source round-robin cursor differs from its policy or membership");
      if (source._actorIncarnation == 0)
      {
        require(source == ProgressState{}, code, "Unattached Source contains processing state");
      }
      if (source._pinSequence != 0)
      {
        require(options._acknowledged && source._actorIncarnation != 0 && source._pinInput < options._bindings.size() &&
                    source._pinSequence <= options._bindings[source._pinInput]._publicationCapacity &&
                    source._pinIssuance != 0 && source._pinIssuance == source._issuance && source._dequeuedAt,
                code, "Source pin has invalid input, sequence or issuance");
      }
      else
      {
        require(source._pinInput == progress_no_index && source._pinIssuance == 0 && !source._dequeuedAt,
                code, "Idle Source retains pin fields");
      }
      require(options._acknowledged || source._issuance == 0, code, "Acknowledgment-free Source contains issuance state");
    }

    void encode_source(std::span<std::byte, progress_state_bytes> bytes, const ProgressState& source)
    {
      write_unsigned_le<std::uint64_t>(bytes, 0, source._actorIncarnation);
      write_unsigned_le<std::uint64_t>(bytes, 8, source._issuance);
      write_unsigned_le<std::uint64_t>(bytes, 16, index_word(source._pinInput));
      write_unsigned_le<std::uint64_t>(bytes, 24, source._pinSequence);
      write_unsigned_le<std::uint64_t>(bytes, 32, source._pinIssuance);
      write_unsigned_le<std::uint64_t>(bytes, 40, source._dequeuedAt ? 1 : 0);
      write_unsigned_le<std::uint64_t>(bytes, 48, time_word(source._dequeuedAt));
      write_unsigned_le<std::uint64_t>(bytes, 56, index_word(source._roundRobinCursor));
      write_unsigned_le<std::uint64_t>(bytes, 64, source._fairRound);
      write_unsigned_le<std::uint64_t>(bytes, 72, source._randomState);
      write_unsigned_le<std::uint64_t>(bytes, 80, index_word(source._pendingGapInput));
      write_unsigned_le<std::uint64_t>(bytes, 88, source._pendingGapEntry);
      write_unsigned_le<std::uint64_t>(bytes, 96, source._reservedGenerations);
    }

    ProgressState decode_source(std::span<const std::byte> bytes, const ProgressOptions& options)
    {
      const auto flags = read_unsigned_le<std::uint64_t>(bytes, 40);
      require(flags <= 1 && all_zero(bytes.subspan(104)), ErrorCode::IoError, "Invalid Source working-state encoding");
      ProgressState source;
      source._actorIncarnation = read_unsigned_le<std::uint64_t>(bytes, 0);
      source._issuance = read_unsigned_le<std::uint64_t>(bytes, 8);
      source._pinInput = read_index(bytes, 16, options._bindings.size());
      source._pinSequence = read_unsigned_le<std::uint64_t>(bytes, 24);
      source._pinIssuance = read_unsigned_le<std::uint64_t>(bytes, 32);
      source._dequeuedAt = read_time(bytes, 48, flags != 0);
      source._roundRobinCursor = read_index(bytes, 56, options._bindings.size());
      source._fairRound = read_unsigned_le<std::uint64_t>(bytes, 64);
      source._randomState = read_unsigned_le<std::uint64_t>(bytes, 72);
      source._pendingGapInput = read_index(bytes, 80, options._bindings.size());
      source._pendingGapEntry = read_unsigned_le<std::uint64_t>(bytes, 88);
      source._reservedGenerations = read_unsigned_le<std::uint64_t>(bytes, 96);
      validate_source(source, options, ErrorCode::IoError);
      return source;
    }

    void validate_input(const ProgressInputState& input, const ProgressBinding& binding, bool acknowledged,
                        std::uint64_t fairRound, ErrorCode code)
    {
      require(input._firstLoss == 0 && input._restartFloor == 0 && input._gapCount == 0,
              code, "Input progress contains unsupported loss state");
      require(input._budgetRound <= fairRound &&
                  (input._budgetRound == 0 ? input._remainingBudget == 0 : input._remainingBudget < binding._priority) &&
                  (fairRound == 0 || (input._budgetRound != 0) == (input._credit != 0)),
              code, "Input budget has an invalid round or remaining allowance");
      require(input._acknowledged <= binding._publicationCapacity && input._resolved == input._acknowledged &&
                  input._credit >= input._acknowledged && input._credit <= binding._publicationCapacity &&
                  input._credit - input._acknowledged <= 1 &&
                  bool(input._lastAcknowledgedAt) == (input._acknowledged != 0),
              code, "Input credit, resolution or certified watermark is invalid");
      if (input._credit != input._acknowledged)
      {
        require(input._protectedSequence == input._acknowledged + 1 && input._protectedReference != 0,
                code, "Input returned credit without protecting its pending message");
      }
      else
      {
        require(input._protectedSequence == 0 && input._protectedReference == 0,
                code, "Resolved input retains a protected pending head");
      }
      require(acknowledged || input == ProgressInputState{}, code, "Acknowledgment-free Source contains durable input delivery state");
    }

    void encode_input(std::span<std::byte, progress_input_bytes> bytes, const ProgressInputState& input)
    {
      write_unsigned_le<std::uint64_t>(bytes, 0, input._acknowledged);
      write_unsigned_le<std::uint64_t>(bytes, 8, input._resolved);
      write_unsigned_le<std::uint64_t>(bytes, 16, input._credit);
      write_unsigned_le<std::uint64_t>(bytes, 24, input._protectedSequence);
      write_unsigned_le<std::uint64_t>(bytes, 32, input._protectedReference);
      write_unsigned_le<std::uint64_t>(bytes, 40, input._budgetRound);
      write_unsigned_le<std::uint64_t>(bytes, 48, input._remainingBudget);
      write_unsigned_le<std::uint64_t>(bytes, 56, input._lastAcknowledgedAt ? 1 : 0);
      write_unsigned_le<std::uint64_t>(bytes, 64, time_word(input._lastAcknowledgedAt));
      write_unsigned_le<std::uint64_t>(bytes, 72, input._firstLoss);
      write_unsigned_le<std::uint64_t>(bytes, 80, input._restartFloor);
      write_unsigned_le<std::uint64_t>(bytes, 88, input._gapCount);
    }

    ProgressInputState decode_input(std::span<const std::byte> bytes, const ProgressBinding& binding, bool acknowledged,
                                    std::uint64_t fairRound)
    {
      const auto flags = read_unsigned_le<std::uint64_t>(bytes, 56);
      require(flags <= 1 && all_zero(bytes.subspan(96)), ErrorCode::IoError, "Invalid input working-state encoding");
      ProgressInputState input;
      input._acknowledged = read_unsigned_le<std::uint64_t>(bytes, 0);
      input._resolved = read_unsigned_le<std::uint64_t>(bytes, 8);
      input._credit = read_unsigned_le<std::uint64_t>(bytes, 16);
      input._protectedSequence = read_unsigned_le<std::uint64_t>(bytes, 24);
      input._protectedReference = read_unsigned_le<std::uint64_t>(bytes, 32);
      input._budgetRound = read_unsigned_le<std::uint64_t>(bytes, 40);
      input._remainingBudget = read_unsigned_le<std::uint64_t>(bytes, 48);
      input._lastAcknowledgedAt = read_time(bytes, 64, flags != 0);
      input._firstLoss = read_unsigned_le<std::uint64_t>(bytes, 72);
      input._restartFloor = read_unsigned_le<std::uint64_t>(bytes, 80);
      input._gapCount = read_unsigned_le<std::uint64_t>(bytes, 88);
      validate_input(input, binding, acknowledged, fairRound, ErrorCode::IoError);
      return input;
    }

    void validate_group(const ProgressGroupState& group, const ProgressOptions& options,
                          const ProgressLayout& layout, std::size_t index, ErrorCode code)
    {
      require(group._lastSelectedInput == progress_no_index ||
                  (options._acknowledged && group._lastSelectedInput < options._bindings.size() &&
                   options._bindings[group._lastSelectedInput]._priority == layout._groupPriorities[index]),
              code, "Priority-group cursor is outside its group");
    }

    void encode_group(std::span<std::byte, progress_group_bytes> bytes, const ProgressGroupState& group)
    {
      write_unsigned_le<std::uint64_t>(bytes, 0, index_word(group._lastSelectedInput));
    }

    ProgressGroupState decode_group(std::span<const std::byte> bytes, const ProgressOptions& options,
                                       const ProgressLayout& layout, std::size_t index)
    {
      require(all_zero(bytes.subspan(8)), ErrorCode::IoError, "Priority-group reserved bytes are nonzero");
      ProgressGroupState group{read_index(bytes, 0, options._bindings.size())};
      validate_group(group, options, layout, index, ErrorCode::IoError);
      return group;
    }

    void validate_receipt(const ProgressReceipt& receipt, ErrorCode code)
    {
      require(receipt._state == ProgressReceiptState::Pending || receipt._state == ProgressReceiptState::Issued ||
                  receipt._state == ProgressReceiptState::Acknowledged,
              code, "Unsupported progress receipt state");
      if (receipt._consumerIncarnation == 0)
      {
        require(receipt == ProgressReceipt{}, code, "Never-issued receipt contains issuance fields");
      }
      else
      {
        require(receipt._issuance != 0 && receipt._dequeuedAt &&
                    bool(receipt._acknowledgedAt) == (receipt._state == ProgressReceiptState::Acknowledged),
                code, "Receipt issuance or time presence is invalid");
      }
    }

    void encode_receipt(std::span<std::byte, progress_receipt_bytes> bytes, const ProgressReceipt& receipt)
    {
      write_unsigned_le<std::uint64_t>(bytes, 0, static_cast<std::uint64_t>(receipt._state));
      write_unsigned_le<std::uint64_t>(bytes, 8, receipt._consumerIncarnation);
      write_unsigned_le<std::uint64_t>(bytes, 16, receipt._issuance);
      write_unsigned_le<std::uint64_t>(bytes, 24, (receipt._dequeuedAt ? 1u : 0u) | (receipt._acknowledgedAt ? 2u : 0u));
      write_unsigned_le<std::uint64_t>(bytes, 32, time_word(receipt._dequeuedAt));
      write_unsigned_le<std::uint64_t>(bytes, 40, time_word(receipt._acknowledgedAt));
    }

    ProgressReceipt decode_receipt(std::span<const std::byte> bytes)
    {
      ANGARIA_DIAGNOSTIC_COUNT(ProgressReceiptDecodes, 1);
      const auto flags = read_unsigned_le<std::uint64_t>(bytes, 24);
      require(flags <= 3 && all_zero(bytes.subspan(48)), ErrorCode::IoError, "Invalid receipt encoding");
      ProgressReceipt receipt;
      receipt._state = static_cast<ProgressReceiptState>(read_unsigned_le<std::uint64_t>(bytes, 0));
      receipt._consumerIncarnation = read_unsigned_le<std::uint64_t>(bytes, 8);
      receipt._issuance = read_unsigned_le<std::uint64_t>(bytes, 16);
      receipt._dequeuedAt = read_time(bytes, 32, (flags & 1) != 0);
      receipt._acknowledgedAt = read_time(bytes, 40, (flags & 2) != 0);
      validate_receipt(receipt, ErrorCode::IoError);
      return receipt;
    }

    void validate_pin(const ProgressState& source, const ProgressInputState& input, ErrorCode code)
    {
      require(source._pinSequence == input._protectedSequence && source._pinSequence == input._acknowledged + 1 &&
                  source._pinSequence == input._credit,
              code, "Global Source pin differs from its selected input head");
    }

    void debit_fair_budget(ProgressState& source, ProgressInputState& input, std::uint8_t priority, bool replenish)
    {
      auto allowance = fair_allowance(source._fairRound, input._budgetRound, input._remainingBudget, priority);
      require(replenish == (allowance == 0), ErrorCode::InvalidArgument,
              "Fair issuance must replenish precisely when its chosen input has no allowance");
      if (replenish)
      {
        require(source._fairRound != std::numeric_limits<std::uint64_t>::max(), ErrorCode::CapacityExceeded,
                "Fair Source round is exhausted");
        ++source._fairRound;
        allowance = priority;
      }
      input._budgetRound = source._fairRound;
      input._remainingBudget = allowance - 1;
    }

    void validate_image(const ProgressImage& image, const ProgressOptions& options, const ProgressLayout& layout, ErrorCode code)
    {
      require(image._generation != 0, code, "Progress operation generation is zero");
      validate_source(image._source, options, code);
      validate_receipt(image._receipt, code);
      require(image._inputIndex == progress_no_index || image._inputIndex < options._bindings.size(),
              code, "Progress image input index exceeds membership");
      require(image._groupIndex == progress_no_index || image._groupIndex < layout._groupPriorities.size(),
              code, "Progress image group index exceeds reservation");
      if (image._inputIndex == progress_no_index)
      {
        require(image._input == ProgressInputState{} && image._receiptSequence == 0,
                code, "Input-free image carries input or receipt state");
      }
      else
      {
        require(options._acknowledged, code, "Acknowledgment-free operation changes an input row");
        validate_input(image._input, options._bindings[image._inputIndex], options._acknowledged,
                       image._source._fairRound, code);
      }
      if (image._groupIndex == progress_no_index)
      {
        require(image._group == ProgressGroupState{}, code, "Group-free image carries a priority cursor");
      }
      else
      {
        validate_group(image._group, options, layout, image._groupIndex, code);
      }
      if (image._source._pinSequence != 0)
      {
        require(image._generation != std::numeric_limits<std::uint64_t>::max(), code,
                "Selected pin leaves no terminal resolution generation");
        require(image._source._pinInput == image._inputIndex, code, "Pinned image omits its selected input");
        validate_pin(image._source, image._input, code);
      }
      if (options._selection == SelectionPolicy::Fair)
      {
        require(image._source._actorIncarnation != 0, code, "Selected Fair image has no attached owner");
        if (image._source._pinSequence != 0)
        {
          require(image._input._budgetRound == image._source._fairRound && image._groupIndex != progress_no_index &&
                      image._group._lastSelectedInput == image._inputIndex,
                  code, "Fair issuance lacks its selected round debit or group cursor");
        }
        else
        {
          require(image._groupIndex == progress_no_index, code, "Fair operation rotated a priority group without issuing");
        }
      }
      if (options._selection == SelectionPolicy::WeightedRandom)
      {
        require(image._source._actorIncarnation != 0, code, "Selected WeightedRandom image has no attached owner");
        if (options._acknowledged && image._generation == 1)
        {
          require(image._source._randomState == options._effectiveSeed, code,
                  "First WeightedRandom attachment differs from its effective seed");
        }
      }
      if (image._receiptSequence == 0)
      {
        require(image._receipt == ProgressReceipt{} && image._source._pinSequence == 0,
                code, "Image omits a changed pin receipt");
      }
      else
      {
        require(image._inputIndex != progress_no_index && image._receiptSequence <=
                    options._bindings[image._inputIndex]._publicationCapacity &&
                    image._receiptSequence <= image._input._credit && image._receipt._consumerIncarnation != 0 &&
                    image._receipt._consumerIncarnation <= image._source._actorIncarnation,
                code, "Receipt lies outside selected input progress");
        if (image._receipt._state == ProgressReceiptState::Issued)
        {
          require(image._receiptSequence == image._source._pinSequence &&
                      image._receipt._consumerIncarnation == image._source._actorIncarnation &&
                      image._receipt._issuance == image._source._pinIssuance &&
                      image._receipt._dequeuedAt == image._source._dequeuedAt,
                  code, "Issued receipt differs from the Source pin");
        }
        else if (image._receipt._state == ProgressReceiptState::Acknowledged)
        {
          require(image._source._pinSequence == 0 && image._receiptSequence == image._input._acknowledged &&
                      image._receipt._acknowledgedAt == image._input._lastAcknowledgedAt,
                  code, "Acknowledged receipt differs from its input watermark");
        }
        else
        {
          require(image._source._pinSequence == 0 && image._receiptSequence == image._input._acknowledged + 1 &&
                      image._receiptSequence == image._input._protectedSequence,
                  code, "Released receipt is not the input's protected pending head");
        }
      }
    }

    ImageBytes encode_image(const ProgressImage& image, const ProgressOptions& options)
    {
      // One zeroed image supplies every canonical row, including absent rows
      // and their reserved bytes. Encode directly into its final row slices.
      ImageBytes bytes{};
      write_unsigned_le<std::uint64_t>(bytes, 0, image._generation);
      write_unsigned_le<std::uint64_t>(bytes, 8, options._session._high);
      write_unsigned_le<std::uint64_t>(bytes, 16, options._session._low);
      write_unsigned_le<std::uint16_t>(bytes, 24, static_cast<std::uint16_t>(options._source));
      write_unsigned_le<std::uint16_t>(bytes, 26, static_cast<std::uint16_t>(options._consumer));
      write_unsigned_le<std::uint16_t>(bytes, 28, selection_word(options._selection));
      write_unsigned_le<std::uint16_t>(bytes, 30, options._acknowledged ? 1 : 0);
      write_unsigned_le<std::uint64_t>(bytes, 32, index_word(image._inputIndex));
      write_unsigned_le<std::uint64_t>(bytes, 40, index_word(image._groupIndex));
      write_unsigned_le<std::uint64_t>(bytes, 48, image._receiptSequence);
      auto payload = std::span{bytes};
      encode_source(payload.subspan<image_source_offset, progress_state_bytes>(), image._source);
      if (image._inputIndex != progress_no_index)
      {
        encode_input(payload.subspan<image_input_offset, progress_input_bytes>(), image._input);
      }
      if (image._groupIndex != progress_no_index)
      {
        encode_group(payload.subspan<image_group_offset, progress_group_bytes>(), image._group);
      }
      if (image._receiptSequence != 0)
      {
        encode_receipt(payload.subspan<image_receipt_offset, progress_receipt_bytes>(), image._receipt);
      }
      return bytes;
    }

    ProgressImage decode_image(std::span<const std::byte> bytes, const ProgressOptions& options,
                                  const ProgressLayout& layout, std::uint64_t selected)
    {
      require(read_unsigned_le<std::uint64_t>(bytes, 0) == selected &&
                  read_unsigned_le<std::uint64_t>(bytes, 8) == options._session._high &&
                  read_unsigned_le<std::uint64_t>(bytes, 16) == options._session._low &&
                  read_unsigned_le<std::uint16_t>(bytes, 24) == static_cast<std::uint16_t>(options._source) &&
                  read_unsigned_le<std::uint16_t>(bytes, 26) == static_cast<std::uint16_t>(options._consumer) &&
                  read_unsigned_le<std::uint16_t>(bytes, 28) == selection_word(options._selection) &&
                  read_unsigned_le<std::uint16_t>(bytes, 30) == (options._acknowledged ? 1 : 0) &&
                  all_zero(bytes.subspan(56, 8)) && all_zero(bytes.subspan(400)),
              ErrorCode::IoError, "Selected image generation, Source context or reserved fields are invalid");
      ProgressImage image;
      image._generation = selected;
      image._source = decode_source(bytes.subspan(64, progress_state_bytes), options);
      image._inputIndex = read_index(bytes, 32, options._bindings.size());
      image._groupIndex = read_index(bytes, 40, layout._groupPriorities.size());
      image._receiptSequence = read_unsigned_le<std::uint64_t>(bytes, 48);
      if (image._inputIndex != progress_no_index)
      {
        image._input = decode_input(bytes.subspan(192, progress_input_bytes), options._bindings[image._inputIndex],
                                    options._acknowledged, image._source._fairRound);
      }
      else
      {
        require(all_zero(bytes.subspan(192, progress_input_bytes)), ErrorCode::IoError, "Absent input image is nonzero");
      }
      if (image._groupIndex != progress_no_index)
      {
        image._group = decode_group(bytes.subspan(320, progress_group_bytes), options, layout, image._groupIndex);
      }
      else
      {
        require(all_zero(bytes.subspan(320, progress_group_bytes)), ErrorCode::IoError, "Absent group image is nonzero");
      }
      image._receipt = decode_receipt(bytes.subspan(336, progress_receipt_bytes));
      validate_image(image, options, layout, ErrorCode::IoError);
      return image;
    }
  } // namespace

  Result<ProgressLayout> progress_layout(const ProgressOptions& options)
  {
    return protect<ProgressLayout>([&] { return checked_layout(options); });
  }

  struct ProgressStore::State
  {
    mapped::NativeClaim _claim;
    mapped::NativeFile _file;
    mapped::MappedRegion _mapping;
    ProgressOptions _options;
    ProgressLayout _layout;
    std::span<std::byte> _bytes;
    std::optional<mapped::AtomicWord> _selector;
    std::optional<mapped::AtomicWord> _applied;
    ProgressSnapshot _current;
    std::vector<ProgressInputState> _inputs;
    std::vector<ProgressGroupState> _groups;
    std::vector<std::uint64_t> _inputGroups;
    ProgressObserver* _observer{};
    std::optional<TaskClaim> _openingActor;
    std::thread::id _thread{std::this_thread::get_id()};
    bool _threadBound{true};
    bool _failed{};
    bool _busy{};
    // Append private cache storage so established hot members keep their layout.
    ReceiptBytes _pinnedReceiptBytes;
    std::uint64_t _pinnedReceiptGeneration{}; // Zero is invalid; active pins have a nonzero generation.

    void check(bool allowFailed = false) const
    {
      value(_claim.check_owner());
      require(!_threadBound || _thread == std::this_thread::get_id(), ErrorCode::WrongOwner, "Source progress belongs to another thread");
      require(!_busy, ErrorCode::InvalidState, "Source progress cannot reenter");
      require(allowFailed || !_failed, ErrorCode::IoError, "Source progress needs settlement after an interrupted commit");
    }

    void checkpoint(ProgressCheckpoint point)
    {
      if (_observer)
      {
        value(_observer->checkpoint(point));
      }
    }

    std::span<std::byte> input_bytes(std::size_t index) const
    {
      require(index < _inputs.size(), ErrorCode::InvalidArgument, "Input index exceeds Source membership");
      return _bytes.subspan(static_cast<std::size_t>(_layout._inputsOffset) + index * progress_input_bytes, progress_input_bytes);
    }

    std::span<std::byte> group_bytes(std::size_t index) const
    {
      require(index < _groups.size(), ErrorCode::InvalidArgument, "Group index exceeds Source priority groups");
      return _bytes.subspan(static_cast<std::size_t>(_layout._groupsOffset) + index * progress_group_bytes, progress_group_bytes);
    }

    std::span<std::byte> receipt_bytes(std::size_t input, std::uint64_t sequence) const
    {
      require(_options._acknowledged, ErrorCode::UnsupportedPolicy, "Source has no processing receipt ledger");
      require(input < _options._bindings.size() && sequence != 0 && sequence <= _options._bindings[input]._publicationCapacity,
              ErrorCode::InvalidArgument, "Receipt input or sequence exceeds its reservation");
      return _bytes.subspan(static_cast<std::size_t>(_layout._receiptOffsets[input] +
          (sequence - 1) * progress_receipt_bytes), progress_receipt_bytes);
    }

    std::span<std::byte, progress_image_bytes> image_bytes(std::uint64_t generation) const
    {
      return std::span<std::byte, progress_image_bytes>{_bytes.data() +
          static_cast<std::size_t>(_layout._imagesOffset + (generation & 1) * progress_image_bytes), progress_image_bytes};
    }

    ProgressReceipt checked_receipt(std::size_t input, std::uint64_t sequence) const
    {
      const auto receipt = decode_receipt(receipt_bytes(input, sequence));
      const auto& source = _current._source;
      const auto& state = _inputs[input];
      const bool pinned = source._pinInput == input && source._pinSequence == sequence;
      require(receipt._consumerIncarnation <= source._actorIncarnation &&
                  (receipt._consumerIncarnation < source._actorIncarnation || receipt._issuance <= source._issuance) &&
                  (sequence > state._acknowledged || receipt._state == ProgressReceiptState::Acknowledged) &&
                  (sequence <= state._acknowledged || receipt._state != ProgressReceiptState::Acknowledged) &&
                  ((receipt._state == ProgressReceiptState::Issued) == pinned),
              ErrorCode::IoError, "Receipt differs from committed input/global pin state");
      if (pinned)
      {
        require(receipt._consumerIncarnation == source._actorIncarnation && receipt._issuance == source._pinIssuance &&
                    receipt._dequeuedAt == source._dequeuedAt,
                ErrorCode::IoError, "Receipt differs from the committed pin");
      }
      return receipt;
    }

    void cache_pinned_receipt(const ProgressImage& image,
                             std::span<const std::byte, progress_image_bytes> encoded)
    {
      _pinnedReceiptGeneration = 0;
      if (image._source._pinSequence != 0)
      {
        const auto receipt = encoded.subspan<image_receipt_offset, progress_receipt_bytes>();
        // Expected bytes come from the validated/derived canonical operation,
        // never from a potentially corrupt live working receipt.
        std::copy(receipt.begin(), receipt.end(), _pinnedReceiptBytes.begin());
        _pinnedReceiptGeneration = image._generation;
      }
    }

    ProgressReceipt pinned_receipt(std::size_t input, std::uint64_t sequence) const
    {
      // The caller already checked the exact token against this Store's Source.
      // Generations never wrap; issue and actor replacement each advance one.
      // Matching the privately copied image's generation binds its input,
      // sequence, actor, issuance and time without duplicating those cached keys.
      require(_pinnedReceiptGeneration == _current._generation,
              ErrorCode::IoError, "Receipt cache differs from the current Source pin");
      const auto live = receipt_bytes(input, sequence);
      ANGARIA_DIAGNOSTIC_COUNT(ProgressReceiptComparisons, 1);
      require(std::memcmp(_pinnedReceiptBytes.data(), live.data(), progress_receipt_bytes) == 0,
              ErrorCode::IoError, "Live receipt bytes differ from the committed Source pin");
      // validate_image permits an active pin only with an Issued receipt whose
      // actor, issuance and dequeue time equal Source state, with no ACK time.
      // Bounded issuance constructs the same invariant; cold decode checks it.
      const auto& source = _current._source;
      return {ProgressReceiptState::Issued, source._actorIncarnation, source._pinIssuance, source._dequeuedAt, {}};
    }

    void begin_image(ProgressImage& image) const
    {
      image._generation = _current._generation + 1;
      image._source = _current._source;
    }

    void resolve_image(ProgressImage& image, DeliveryToken token, std::optional<UtcTimestamp> acknowledgedAt) const
    {
      require(_options._acknowledged, ErrorCode::UnsupportedPolicy, "Source has no processing acknowledgment obligation");
      const auto& source = _current._source;
      require(source._pinSequence != 0, ErrorCode::StaleDelivery, "Source has no current processing pin");
      const auto index = static_cast<std::size_t>(source._pinInput);
      const DeliveryToken expected{{_options._session, _options._consumer, source._actorIncarnation},
          _options._source, _options._bindings[index]._queue, source._pinSequence, source._pinIssuance};
      require(token == expected, ErrorCode::StaleDelivery, "Delivery token does not identify the Source's current issuance");
      require(_current._generation != std::numeric_limits<std::uint64_t>::max(),
              ErrorCode::CapacityExceeded, "Source progress generation is exhausted");
      begin_image(image);
      image._inputIndex = index;
      image._input = _inputs[index];
      image._receiptSequence = source._pinSequence;
      // Compare the complete live row with the independently retained canonical
      // bytes before reusing decoded fields. A corrupt receipt is never normalized.
      image._receipt = pinned_receipt(index, source._pinSequence);
      image._receipt._state = acknowledgedAt ? ProgressReceiptState::Acknowledged : ProgressReceiptState::Pending;
      image._receipt._acknowledgedAt = acknowledgedAt;
      if (acknowledgedAt)
      {
        image._input._acknowledged = source._pinSequence;
        image._input._resolved = source._pinSequence;
        image._input._protectedSequence = 0;
        image._input._protectedReference = 0;
        image._input._lastAcknowledgedAt = acknowledgedAt;
      }
      image._source._pinInput = progress_no_index;
      image._source._pinSequence = 0;
      image._source._pinIssuance = 0;
      image._source._dequeuedAt.reset();
    }

    void validate_transition(const ProgressImage& image) const
    {
      const auto& old = _current._source;
      const auto& after = image._source;
      require(_current._generation != std::numeric_limits<std::uint64_t>::max() &&
                  image._generation == _current._generation + 1 && after._actorIncarnation >= old._actorIncarnation,
              ErrorCode::InvalidArgument, "Source operation skips or reverses its generation/actor");
      const bool replacement = after._actorIncarnation != old._actorIncarnation;
      const bool issue = !replacement && old._pinSequence == 0 && after._pinSequence != 0;
      const bool resolve = !replacement && old._pinSequence != 0 && after._pinSequence == 0;
      require(replacement || issue || resolve, ErrorCode::InvalidArgument, "Source operation does not attach, issue or resolve");
      if (replacement)
      {
        const auto expectedRound = _options._acknowledged && _options._selection == SelectionPolicy::Fair &&
            old._actorIncarnation == 0 ? fair_initial_round : old._fairRound;
        const auto expectedSeed = _options._acknowledged && _options._selection == SelectionPolicy::WeightedRandom &&
            old._actorIncarnation == 0 ? _options._effectiveSeed : old._randomState;
        require(after._issuance == 0 && after._pinSequence == 0 &&
                    after._roundRobinCursor == old._roundRobinCursor && after._fairRound == expectedRound &&
                    after._randomState == expectedSeed &&
                    image._groupIndex == progress_no_index &&
                    image._receiptSequence == old._pinSequence &&
                    image._inputIndex == (old._pinSequence == 0 ? progress_no_index : old._pinInput),
                ErrorCode::InvalidArgument, "Source replacement changes scheduling or omits predecessor release");
        if (old._pinSequence != 0)
        {
          require(image._input == _inputs[old._pinInput] && image._receipt._state == ProgressReceiptState::Pending &&
                      image._receipt._consumerIncarnation == old._actorIncarnation &&
                      image._receipt._issuance == old._pinIssuance && image._receipt._dequeuedAt == old._dequeuedAt,
                  ErrorCode::InvalidArgument, "Replacement did not retain the predecessor's protected message");
        }
        return;
      }
      require(_options._acknowledged && image._inputIndex < _inputs.size(),
              ErrorCode::InvalidArgument, "Processing operation has no acknowledged input");
      const auto& beforeInput = _inputs[image._inputIndex];
      if (issue)
      {
        require(image._generation != std::numeric_limits<std::uint64_t>::max(),
                ErrorCode::CapacityExceeded, "Fresh issuance must reserve a terminal resolution generation");
        require(old._issuance != std::numeric_limits<std::uint64_t>::max() && after._issuance == old._issuance + 1 &&
                    after._pinInput == image._inputIndex && after._pinSequence == beforeInput._acknowledged + 1 &&
                    image._receiptSequence == after._pinSequence && image._receipt._state == ProgressReceiptState::Issued,
                ErrorCode::InvalidArgument, "Fresh Source issuance is inconsistent");
        auto expected = beforeInput;
        expected._credit = after._pinSequence;
        expected._protectedSequence = after._pinSequence;
        expected._protectedReference = image._input._protectedReference;
        if (_options._selection == SelectionPolicy::Fair)
        {
          auto expectedSource = old;
          debit_fair_budget(expectedSource, expected, _options._bindings[image._inputIndex]._priority,
                           after._fairRound != old._fairRound);
          require(after._fairRound == expectedSource._fairRound, ErrorCode::InvalidArgument,
                  "Fair issuance did not preserve or advance its round by one");
        }
        require(image._input == expected && (beforeInput._protectedSequence == 0 ||
                    beforeInput._protectedReference == image._input._protectedReference),
                ErrorCode::InvalidArgument, "Issuance changed unrelated input state or the protected reference");
        if (_options._selection == SelectionPolicy::RoundRobin)
        {
          require(after._roundRobinCursor == image._inputIndex && image._groupIndex == progress_no_index,
                  ErrorCode::InvalidArgument, "RoundRobin issuance did not advance exactly its Source cursor");
        }
        else if (uses_ranked_source_selection(_options._selection))
        {
          require(after._roundRobinCursor == old._roundRobinCursor && image._groupIndex == _inputGroups[image._inputIndex] &&
                      image._group._lastSelectedInput == image._inputIndex,
                  ErrorCode::InvalidArgument, "Ranked issuance did not advance exactly its priority-group cursor");
        }
        // WeightedRandom has no group or RoundRobin cursor. Its owner already
        // checked the frozen ready set and supplied the proposed after-state.
      }
      else
      {
        require(image._inputIndex == old._pinInput && after._issuance == old._issuance &&
                    after._roundRobinCursor == old._roundRobinCursor && after._fairRound == old._fairRound &&
                    after._randomState == old._randomState &&
                    image._groupIndex == progress_no_index &&
                    image._receiptSequence == old._pinSequence &&
                    image._receipt._consumerIncarnation == old._actorIncarnation &&
                    image._receipt._issuance == old._pinIssuance && image._receipt._dequeuedAt == old._dequeuedAt,
                ErrorCode::InvalidArgument, "Resolution differs from the current global pin");
        auto expected = beforeInput;
        if (image._receipt._state == ProgressReceiptState::Acknowledged)
        {
          expected._acknowledged = old._pinSequence;
          expected._resolved = old._pinSequence;
          expected._protectedSequence = 0;
          expected._protectedReference = 0;
          expected._lastAcknowledgedAt = image._receipt._acknowledgedAt;
        }
        else
        {
          require(image._receipt._state == ProgressReceiptState::Pending,
                  ErrorCode::InvalidArgument, "Resolution neither acknowledges nor releases");
        }
        require(image._input == expected, ErrorCode::InvalidArgument, "Resolution changes unrelated input progress");
      }
    }

    void install(const ProgressImage& image, std::span<const std::byte, progress_image_bytes> encoded)
    {
      // Ordinary commits reuse their just-encoded image. Recovery reuses the
      // selected mapped image after decoding and validating it under ownership.
      // Working rows never overlap either image, including partial writes.
      if (image._receiptSequence != 0)
      {
        const auto receipt = encoded.subspan<image_receipt_offset, progress_receipt_bytes>();
        auto destination = receipt_bytes(image._inputIndex, image._receiptSequence);
        std::copy_n(receipt.begin(), 8, destination.begin());
        checkpoint(ProgressCheckpoint::PartialReceipt);
        std::copy(receipt.begin() + 8, receipt.end(), destination.begin() + 8);
      }
      checkpoint(ProgressCheckpoint::ReceiptInstalled);
      if (image._inputIndex != progress_no_index)
      {
        const auto input = encoded.subspan<image_input_offset, progress_input_bytes>();
        auto destination = input_bytes(image._inputIndex);
        std::copy_n(input.begin(), 24, destination.begin());
        checkpoint(ProgressCheckpoint::PartialInput);
        std::copy(input.begin() + 24, input.end(), destination.begin() + 24);
        _inputs[image._inputIndex] = image._input;
      }
      checkpoint(ProgressCheckpoint::InputInstalled);
      if (image._groupIndex != progress_no_index)
      {
        const auto group = encoded.subspan<image_group_offset, progress_group_bytes>();
        auto destination = group_bytes(image._groupIndex);
        std::copy_n(group.begin(), 4, destination.begin());
        checkpoint(ProgressCheckpoint::PartialGroup);
        std::copy(group.begin() + 4, group.end(), destination.begin() + 4);
        _groups[image._groupIndex] = image._group;
      }
      checkpoint(ProgressCheckpoint::GroupInstalled);
      const auto source = encoded.subspan<image_source_offset, progress_state_bytes>();
      auto destination = _bytes.subspan(static_cast<std::size_t>(_layout._sourceOffset), progress_state_bytes);
      std::copy_n(source.begin(), 40, destination.begin());
      checkpoint(ProgressCheckpoint::PartialSource);
      std::copy(source.begin() + 40, source.end(), destination.begin() + 40);
      checkpoint(ProgressCheckpoint::SourceInstalled);
      checkpoint(ProgressCheckpoint::BeforeApplied);
      _applied->publish_control(image._generation);
      _current = {image._generation, image._source};
      cache_pinned_receipt(image, encoded);
      checkpoint(ProgressCheckpoint::AppliedPublished);
    }

    OperationResult publish(const ProgressImage& image)
    {
      bool committed{};
      bool entered{};
      try
      {
        const auto encoded = encode_image(image, _options);
        _busy = true;
        entered = true;
        auto destination = image_bytes(image._generation);
        std::copy_n(encoded.begin(), 64, destination.begin());
        checkpoint(ProgressCheckpoint::PartialImage);
        std::copy(encoded.begin() + 64, encoded.end(), destination.begin() + 64);
        checkpoint(ProgressCheckpoint::ImageWritten);
        checkpoint(ProgressCheckpoint::BeforeSelector);
        _selector->publish_control(image._generation);
        committed = true;
        _pinnedReceiptGeneration = 0;
        checkpoint(ProgressCheckpoint::SelectorPublished);
        install(image, encoded);
        _busy = false;
        return std::monostate{};
      }
      catch (const CodecFailure& failure)
      {
        if (entered)
        {
          _busy = false;
          _failed = _failed || committed;
          if (committed)
          {
            _pinnedReceiptGeneration = 0;
          }
        }
        return committed ? Error{ErrorCode::OutcomeUnknown, "Source progress committed; settle before another selection", "recorded_progress"}
                         : failure._error;
      }
      catch (...)
      {
        if (entered)
        {
          _busy = false;
          _failed = _failed || committed;
          if (committed)
          {
            _pinnedReceiptGeneration = 0;
          }
        }
        return Error{committed ? ErrorCode::OutcomeUnknown : ErrorCode::IoError,
                     "Source progress did not return normally; settle before another selection", "recorded_progress"};
      }
    }

    template <typename Function>
    ProgressUpdate update(Function&& derive)
    {
      ProgressUpdate result;
      bool prepared{};
      result._outcome = protect<std::monostate>([&]
      {
        check();
        auto& image = result._image.emplace();
        derive(image);
        prepared = true;
        return value(publish(image));
      });
      if (!prepared)
      {
        result._image.reset();
      }
      return result;
    }

    void settle()
    {
      _pinnedReceiptGeneration = 0;
      const auto selected = _selector->load_acquire();
      const auto applied = _applied->load_acquire();
      require(applied <= selected && (selected == applied || selected - applied == 1),
              ErrorCode::IoError, "Source applied generation differs from its selector");
      std::optional<ProgressImage> image;
      const auto encoded = image_bytes(selected);
      if (selected != 0)
      {
        image = decode_image(encoded, _options, _layout, selected);
      }
      // Binding an already live Task must not finish a newer Source owner's
      // operation before discovering that the caller's claim is stale.
      if (_openingActor)
      {
        require(!image || image->_source._actorIncarnation <= _openingActor->_incarnation,
                ErrorCode::WrongOwner, "Source progress belongs to a newer consumer incarnation");
      }
      const bool interrupted = applied != selected;
      const auto fairRound = image ? image->_source._fairRound : 0;
      for (std::size_t index = 0; index != _inputs.size(); ++index)
      {
        _inputs[index] = interrupted && image->_inputIndex == index ? image->_input :
            decode_input(input_bytes(index), _options._bindings[index], _options._acknowledged, fairRound);
      }
      for (std::size_t index = 0; index != _groups.size(); ++index)
      {
        _groups[index] = interrupted && image->_groupIndex == index ? image->_group :
            decode_group(group_bytes(index), _options, _layout, index);
      }
      if (selected == 0)
      {
        require(all_zero(_bytes.subspan(static_cast<std::size_t>(_layout._sourceOffset), progress_state_bytes)) &&
                    std::all_of(_inputs.begin(), _inputs.end(), [](const auto& input) { return input == ProgressInputState{}; }) &&
                    std::all_of(_groups.begin(), _groups.end(), [](const auto& group) { return group == ProgressGroupState{}; }),
                ErrorCode::IoError, "Unselected Source contains installed progress");
        _current = {};
        return;
      }
      if (interrupted)
      {
        install(*image, encoded);
      }
      else
      {
        require(decode_source(_bytes.subspan(static_cast<std::size_t>(_layout._sourceOffset), progress_state_bytes), _options) == image->_source,
                ErrorCode::IoError, "Installed Source differs from selected image");
        if (image->_inputIndex != progress_no_index)
        {
          require(_inputs[image->_inputIndex] == image->_input, ErrorCode::IoError, "Installed input differs from selected image");
        }
        if (image->_groupIndex != progress_no_index)
        {
          require(_groups[image->_groupIndex] == image->_group, ErrorCode::IoError, "Installed group differs from selected image");
        }
        if (image->_receiptSequence != 0)
        {
          require(decode_receipt(receipt_bytes(image->_inputIndex, image->_receiptSequence)) == image->_receipt,
                  ErrorCode::IoError, "Installed receipt differs from selected image");
        }
        _current = {selected, image->_source};
      }
      if (_current._source._pinSequence != 0)
      {
        validate_pin(_current._source, _inputs[_current._source._pinInput], ErrorCode::IoError);
      }
      if (!interrupted)
      {
        cache_pinned_receipt(*image, encoded);
      }
    }
  };

  ProgressStore::ProgressStore() noexcept = default;
  ProgressStore::~ProgressStore() = default;
  ProgressStore::ProgressStore(ProgressStore&&) noexcept = default;
  ProgressStore& ProgressStore::operator=(ProgressStore&&) noexcept = default;
  ProgressStore::ProgressStore(std::unique_ptr<State> state) noexcept : _state(std::move(state))
  {
  }

  OperationResult ProgressStore::create(const ProgressOptions& options)
  {
    return protect<std::monostate>([&]
    {
      const auto layout = checked_layout(options);
      validate_identities(options);
      auto file = value(mapped::NativeFile::create_exclusive(options._path, layout._fileBytes));
      value(file.reserve(layout._fileBytes));
      const auto identity = value(file.identity());
      for (const auto& binding : options._bindings)
      {
        require(identity != binding._connectionIdentity && identity != binding._producerIdentity,
                ErrorCode::ConfigurationMismatch, "Source progress aliases an input resource");
      }
      auto mapping = value(file.map_read_write(0, layout._fileBytes));
      auto bytes = value(mapping.writable_bytes());
      // A newly extended exclusive file supplies zero receipt pages without
      // faulting every reserved ledger page merely to write those same zeros.
      std::fill(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(layout._receiptsOffset), std::byte{});
      const auto header = header_bytes(options, layout, identity);
      std::copy(header.begin(), header.end(), bytes.begin());
      for (std::size_t index = 0; index != options._bindings.size(); ++index)
      {
        const auto binding = binding_bytes(options, layout, index);
        std::copy(binding.begin(), binding.end(), bytes.begin() + static_cast<std::ptrdiff_t>(
            layout._membershipOffset + index * progress_binding_bytes));
      }
      value(mapped::AtomicWord::bind(bytes, progress_selector_offset)).publish_control(0);
      value(mapped::AtomicWord::bind(bytes, progress_applied_offset)).publish_control(0);
      return std::monostate{};
    });
  }

  Result<ProgressStore> ProgressStore::open(const ProgressOptions& options, ProgressObserver* observer, bool threadBound)
  {
    return protect<ProgressStore>([&]
    {
      return value(open_claimed(options, value(mapped::NativeClaim::acquire_existing(options._path)), observer, threadBound));
    });
  }

  Result<ProgressStore> ProgressStore::open_claimed(const ProgressOptions& options, mapped::NativeClaim claim,
                                                    ProgressObserver* observer, bool threadBound,
                                                    std::optional<TaskClaim> actor)
  {
    return protect<ProgressStore>([&]
    {
      const auto layout = checked_layout(options);
      validate_identities(options);
      require(!actor || (actor->_session == options._session && actor->_task == options._consumer &&
                  actor->_incarnation != 0), ErrorCode::WrongOwner, "Task claim differs from Source progress owner");
      value(claim.check_owner());
      auto state = std::make_unique<State>();
      state->_threadBound = threadBound;
      state->_options = options;
      state->_layout = layout;
      state->_claim = std::move(claim);
      state->_file = value(mapped::NativeFile::open_existing(options._path, mapped::FileAccess::ReadWrite, layout._fileBytes));
      const auto identity = value(state->_file.identity());
      require(value(state->_claim.identity()) == identity && value(state->_file.size()) == layout._fileBytes,
              ErrorCode::ConfigurationMismatch, "Source claim, file or reservation differs");
      for (const auto& binding : options._bindings)
      {
        require(identity != binding._connectionIdentity && identity != binding._producerIdentity,
                ErrorCode::ConfigurationMismatch, "Source progress aliases an input resource");
      }
      HeaderBytes actual{};
      value(state->_file.read_exact(0, actual));
      require(std::equal(progress_magic.begin(), progress_magic.end(), actual.begin(), [](char expected, std::byte stored)
              {
                return static_cast<unsigned char>(expected) == std::to_integer<unsigned char>(stored);
              }), ErrorCode::IoError, "Invalid Source progress magic");
      require(read_unsigned_le<std::uint16_t>(actual, 8) == progress_format_major &&
                  read_unsigned_le<std::uint16_t>(actual, 10) == 0 &&
                  read_unsigned_le<std::uint32_t>(actual, 128) == options._liveAbiProfile &&
                  read_unsigned_le<std::uint16_t>(actual, 132) == progress_synchronization &&
                  read_unsigned_le<std::uint16_t>(actual, 134) == 8 &&
                  read_unsigned_le<std::uint64_t>(actual, 136) == (options._acknowledged ? 3u : 1u),
              ErrorCode::UnsupportedPolicy, "Unsupported Source progress format, profile or features");
      require(actual == header_bytes(options, layout, identity), ErrorCode::ConfigurationMismatch,
              "Source progress differs from its sealed context");
      for (std::size_t index = 0; index != options._bindings.size(); ++index)
      {
        BindingBytes actualBinding{};
        value(state->_file.read_exact(layout._membershipOffset + index * progress_binding_bytes, actualBinding));
        require(actualBinding == binding_bytes(options, layout, index), ErrorCode::ConfigurationMismatch,
                "Source membership differs from its sealed connection/producer identities");
      }
      state->_mapping = value(state->_file.map_read_write(0, layout._fileBytes));
      state->_bytes = value(state->_mapping.writable_bytes());
      state->_selector.emplace(value(mapped::AtomicWord::bind(state->_bytes, progress_selector_offset)));
      state->_applied.emplace(value(mapped::AtomicWord::bind(state->_bytes, progress_applied_offset)));
      state->_inputs.resize(options._bindings.size());
      state->_groups.resize(layout._groupPriorities.size());
      state->_inputGroups.reserve(options._bindings.size());
      for (std::size_t index = 0; index != options._bindings.size(); ++index)
      {
        state->_inputGroups.push_back(group_index(options, layout, index));
      }
      state->_observer = observer;
      state->_openingActor = actor;
      state->settle();
      state->_openingActor.reset();
      return ProgressStore(std::move(state));
    });
  }

  Result<ProgressSnapshot> ProgressStore::snapshot() const
  {
    return protect<ProgressSnapshot>([&]
    {
      require(bool(_state), ErrorCode::InvalidState, "Source progress owner is empty or moved-from");
      _state->check();
      return _state->_current;
    });
  }

  Result<ProgressInputState> ProgressStore::input(std::size_t index) const
  {
    return protect<ProgressInputState>([&]
    {
      require(bool(_state), ErrorCode::InvalidState, "Source progress owner is empty or moved-from");
      _state->check();
      require(index < _state->_inputs.size(), ErrorCode::InvalidArgument, "Input index exceeds Source membership");
      return _state->_inputs[index];
    });
  }

  Result<ProgressGroupState> ProgressStore::group(std::size_t index) const
  {
    return protect<ProgressGroupState>([&]
    {
      require(bool(_state), ErrorCode::InvalidState, "Source progress owner is empty or moved-from");
      _state->check();
      require(index < _state->_groups.size(), ErrorCode::InvalidArgument, "Group index exceeds Source reservation");
      return _state->_groups[index];
    });
  }

  Result<std::size_t> ProgressStore::group_count() const
  {
    return protect<std::size_t>([&]
    {
      require(bool(_state), ErrorCode::InvalidState, "Source progress owner is empty or moved-from");
      _state->check();
      return _state->_groups.size();
    });
  }

  Result<ProgressReceipt> ProgressStore::receipt(std::size_t input, std::uint64_t sequence) const
  {
    return protect<ProgressReceipt>([&]
    {
      require(bool(_state), ErrorCode::InvalidState, "Source progress owner is empty or moved-from");
      _state->check();
      return _state->checked_receipt(input, sequence);
    });
  }

  ProgressUpdate ProgressStore::issue(TaskClaim actor, std::size_t input, std::uint64_t sequence,
                                     std::uint64_t protectedReference, UtcTimestamp dequeuedAt, bool replenishFair,
                                     std::optional<std::uint64_t> randomAfterState)
  {
    if (!_state)
    {
      return {{}, Error{ErrorCode::InvalidState, "Source progress owner is empty or moved-from", "recorded_progress"}};
    }
    return _state->update([&](ProgressImage& image)
    {
      require(_state->_options._acknowledged, ErrorCode::UnsupportedPolicy, "Source has no processing acknowledgment obligation");
      const auto& source = _state->_current._source;
      require(actor == TaskClaim{_state->_options._session, _state->_options._consumer, source._actorIncarnation} &&
                  actor._incarnation != 0,
              ErrorCode::WrongOwner, "Issuing actor differs from the attached Source consumer");
      require(source._pinSequence == 0, ErrorCode::InvalidState, "Source already has a processing pin");
      require(input < _state->_inputs.size(), ErrorCode::InvalidArgument, "Input index exceeds Source membership");
      require(!replenishFair || _state->_options._selection == SelectionPolicy::Fair, ErrorCode::InvalidArgument,
              "Only a Fair issuance can replenish a round");
      if (randomAfterState)
      {
        require(_state->_options._selection == SelectionPolicy::WeightedRandom && _state->_inputs.size() > 1,
                ErrorCode::InvalidArgument, "A random draw requires a multi-input WeightedRandom Source");
      }
      require(_state->_current._generation < std::numeric_limits<std::uint64_t>::max() - 1 &&
                  source._issuance != std::numeric_limits<std::uint64_t>::max(),
              ErrorCode::CapacityExceeded, "Fresh issuance must reserve a terminal progress generation");
      const auto& before = _state->_inputs[input];
      require(before._acknowledged < _state->_options._bindings[input]._publicationCapacity &&
                  sequence == before._acknowledged + 1 && protectedReference != 0,
              ErrorCode::InvalidArgument, "Issuance must identify the next bounded input record");
      require(before._protectedSequence == 0 ||
                  (before._protectedSequence == sequence && before._protectedReference == protectedReference),
              ErrorCode::IoError, "Protected input head differs from its immutable accepted record");
      // The owned caches were validated at open/recovery and every prior
      // update. Copy untouched state once; these bounded assignments preserve
      // its reserved fields, watermarks and time-presence invariants by construction.
      _state->begin_image(image);
      ++image._source._issuance;
      image._source._pinInput = input;
      image._source._pinSequence = sequence;
      image._source._pinIssuance = image._source._issuance;
      image._source._dequeuedAt = dequeuedAt;
      image._inputIndex = input;
      image._input = before;
      image._input._credit = sequence;
      image._input._protectedSequence = sequence;
      image._input._protectedReference = protectedReference;
      if (_state->_options._selection == SelectionPolicy::Fair)
      {
        debit_fair_budget(image._source, image._input, _state->_options._bindings[input]._priority, replenishFair);
      }
      if (_state->_options._selection == SelectionPolicy::RoundRobin)
      {
        image._source._roundRobinCursor = input;
      }
      else if (uses_ranked_source_selection(_state->_options._selection))
      {
        image._groupIndex = _state->_inputGroups[input];
        image._group._lastSelectedInput = input;
      }
      else if (randomAfterState)
      {
        image._source._randomState = *randomAfterState;
      }
      image._receiptSequence = sequence;
      image._receipt = {ProgressReceiptState::Issued, source._actorIncarnation,
          image._source._issuance, dequeuedAt, {}};
    });
  }

  ProgressUpdate ProgressStore::acknowledge(DeliveryToken token, UtcTimestamp acknowledgedAt)
  {
    if (!_state)
    {
      return {{}, Error{ErrorCode::InvalidState, "Source progress owner is empty or moved-from", "recorded_progress"}};
    }
    return _state->update([&](ProgressImage& image)
    {
      _state->resolve_image(image, token, acknowledgedAt);
    });
  }

  ProgressUpdate ProgressStore::release(DeliveryToken token)
  {
    if (!_state)
    {
      return {{}, Error{ErrorCode::InvalidState, "Source progress owner is empty or moved-from", "recorded_progress"}};
    }
    return _state->update([&](ProgressImage& image)
    {
      _state->resolve_image(image, token, {});
    });
  }

  OperationResult ProgressStore::commit(const ProgressImage& image)
  {
    try
    {
      require(bool(_state), ErrorCode::InvalidState, "Source progress owner is empty or moved-from");
      _state->check();
      require(_state->_current._generation != std::numeric_limits<std::uint64_t>::max(),
              ErrorCode::CapacityExceeded, "Source progress generation is exhausted");
      require(image._source._pinSequence == 0 || image._generation != std::numeric_limits<std::uint64_t>::max(),
              ErrorCode::CapacityExceeded, "Fresh issuance must reserve a terminal resolution generation");
      // Arbitrary fixture/cold images retain complete after-state validation.
      // Only the bounded owned-state methods can derive an image internally.
      validate_image(image, _state->_options, _state->_layout, ErrorCode::InvalidArgument);
      _state->validate_transition(image);
      return _state->publish(image);
    }
    catch (const CodecFailure& failure)
    {
      return failure._error;
    }
    catch (...)
    {
      return Error{ErrorCode::IoError, "Source progress did not return normally; settle before another selection", "recorded_progress"};
    }
  }

  OperationResult ProgressStore::recover()
  {
    return protect<std::monostate>([&]
    {
      require(bool(_state), ErrorCode::InvalidState, "Source progress owner is empty or moved-from");
      _state->check(true);
      _state->_busy = true;
      try
      {
        _state->settle();
        _state->_failed = false;
        _state->_busy = false;
      }
      catch (...)
      {
        _state->_busy = false;
        _state->_failed = true;
        _state->_pinnedReceiptGeneration = 0;
        throw;
      }
      return std::monostate{};
    });
  }
} // namespace angaria::detail::recorded
