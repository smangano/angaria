#pragma once

#include "angaria/payload.h"

#include <optional>

namespace angaria::detail
{
  // Immutable after admission. The reference locates the exact native Schema
  // definition. The payload label is resolved at admission, and a bounded
  // profile carries a ceiling instead of a codec.
  struct PayloadBinding
  {
    SchemaId _schema;
    std::uint64_t _reference;
    PayloadProfile _profile;
    PayloadFormat _format;
    std::uint64_t _payloadBytes;
    std::optional<BinaryPayloadCodec> _codec;

    static Result<PayloadBinding> from_snapshot(const RegistrySnapshot& snapshot, SchemaId schema,
                                                 std::uint64_t reference, std::uint64_t fixedLimit,
                                                 std::optional<TextPools> pools = {});

    PayloadFormat format() const noexcept
    {
      return _format;
    }

    bool matches_shape(PayloadFormat format, std::uint64_t actual) const noexcept
    {
      return format == this->format() && (_profile == PayloadProfile::FixedBinary
          ? actual == _payloadBytes : actual <= _payloadBytes);
    }

    OperationResult validate_fresh_payload(PayloadFormat format, std::span<const std::byte> payload) const
    {
      if (format != this->format())
      {
        return Error{ErrorCode::UnsupportedPolicy, "Payload format differs from the admitted schema", "payload.format"};
      }
      if (_codec)
      {
        return _codec->validate(payload);
      }
      if (payload.size() > _payloadBytes)
      {
        return Error{ErrorCode::PayloadTooLarge, "Payload exceeds the schema byte limit", "payload.size"};
      }
      return std::monostate{};
    }

    OperationResult validate_stored_payload(PayloadFormat format, std::span<const std::byte> payload) const
    {
      auto result = validate_fresh_payload(format, payload);
      if (auto* error = std::get_if<Error>(&result))
      {
        error->_code = ErrorCode::IoError;
      }
      return result;
    }
  };
} // namespace angaria::detail
