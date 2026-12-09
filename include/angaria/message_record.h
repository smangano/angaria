#pragma once

#include "angaria/message.h"
#include "angaria/payload.h"

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <ranges>
#include <span>
#include <vector>

namespace angaria
{
  struct MessageRecordView
  {
    MessageHeader _header;
    std::span<const std::byte> _payload;

    MessageView message() const noexcept;
  };

  struct MessageRecord
  {
    MessageHeader _header;
    std::vector<std::byte> _payload;

    MessageRecordView view() const & noexcept;
    MessageRecordView view() const && = delete;
  };

  // Portable application/capture bytes, not a native arena RecordEnvelope or
  // Publication body. All budgets include the fixed header and payload. Version
  // 1 stores publication metadata only: encode rejects delivery-only fields
  // rather than silently discarding them.
  class MessageRecordCodec
  {
  public:
    static constexpr std::uint16_t encoding_version = 1;
    static constexpr std::size_t header_bytes = 80;
    using HeaderBytes = std::array<std::byte, header_bytes>;

    static Result<HeaderBytes> encode_header(const MessageHeader& header, std::uint64_t maxRecordBytes);
    static Result<MessageHeader> decode_header(std::span<const std::byte> header, std::uint64_t maxRecordBytes);
    static Result<std::vector<std::byte>> encode(const MessageHeader& header,
                                                 std::span<const std::byte> payload,
                                                 std::uint64_t maxRecordBytes);
    static OperationResult encode_into(const MessageHeader& header, std::span<const std::byte> payload,
                                         std::span<std::byte> output, std::uint64_t maxRecordBytes);
    static Result<MessageRecordView> decode_view(std::span<const std::byte> record,
                                                  std::uint64_t maxRecordBytes);
    // A temporary owning buffer would leave the decoded payload dangling.
    template <std::ranges::contiguous_range Range>
      requires (!std::ranges::borrowed_range<Range> &&
                std::convertible_to<Range&&, std::span<const std::byte>>)
    static Result<MessageRecordView> decode_view(Range&&, std::uint64_t) = delete;

    static Result<MessageRecord> decode(std::span<const std::byte> record,
                                          std::uint64_t maxRecordBytes);
    // Retain this context from the Session supplying the schema definitions,
    // independently of the record being checked. A SchemaId alone is local to
    // a Session; neither this helper nor a caller-built snapshot authenticates it.
    static Result<std::vector<PayloadValue>> decode_binary(const MessageRecordView& record,
                                                            const BinaryPayloadCodec& codec,
                                                            SessionId schemaSession,
                                                            std::uint64_t maxPooledTextBytes =
                                                                std::numeric_limits<std::uint64_t>::max());
  };
} // namespace angaria
