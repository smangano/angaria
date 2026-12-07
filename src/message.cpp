#include "angaria/message.h"

#include "angaria/detail/checked_arithmetic.h"
#include "message_retention.h"
#include "runtime_state.h"

#include <memory>
#include <utility>

namespace angaria
{
  namespace
  {
    void check_bound_message(const MessageHeader& header, std::span<const std::byte> payload,
                                const std::shared_ptr<const detail::MessageRetention>& retention)
    {
      if (!retention)
      {
        detail::runtime_fail(ErrorCode::InvalidState, "message.context", "Message has no retained decoding context");
      }
      if (header._payloadBytes != payload.size())
      {
        detail::runtime_fail(ErrorCode::InvalidArgument, "message.payload", "Declared payload length must equal the supplied bytes");
      }
      const auto& binding = retention->_binding;
      if (header._schema != binding._schema)
      {
        detail::runtime_fail(ErrorCode::SchemaConflict, "message.schema", "Message schema differs from its retained decoding context");
      }
      if (header._publication != PublicationId{} &&
          header._publication._producer._session != retention->_session)
      {
        detail::runtime_fail(ErrorCode::SchemaConflict, "message.session", "Message publication belongs to a different schema Session");
      }
      if (binding._profile == PayloadProfile::BoundedBytes)
      {
        detail::runtime_value(binding.validate_fresh_payload(header._format, payload));
      }
      else if (header._format != binding.format())
      {
        detail::runtime_fail(ErrorCode::UnsupportedPolicy, "payload.format", "Payload format differs from the admitted schema");
      }
    }
  } // namespace

  MessageView::MessageView(MessageHeader header, std::span<const std::byte> payload) noexcept
      : _header(std::move(header)), _payload(payload)
  {
  }

  Result<Message> MessageView::copy_message(std::uint64_t maxPayloadBytes) const
  {
    try
    {
      check_bound_message(_header, _payload, _retention);
      if (_payload.size() > maxPayloadBytes || !detail::fits_host_size(_payload.size()) ||
          _payload.size() > std::vector<std::byte>{}.max_size())
      {
        detail::runtime_fail(ErrorCode::CapacityExceeded, "message.capacity", "Message exceeds the owning copy byte limit");
      }
      Message result;
      result._header = _header;
      if (!_payload.empty())
      {
        result._payload.assign(_payload.begin(), _payload.end());
      }
      result._retention = _retention;
      return result;
    }
    catch (...)
    {
      return detail::runtime_caught_error();
    }
  }

  SessionId Message::schema_session() const noexcept
  {
    return _retention ? _retention->_session : SessionId{};
  }

  Result<std::vector<PayloadValue>> Message::decode(const BinaryPayloadCodec& codec,
                                                   std::uint64_t maxPooledTextBytes) const
  {
    try
    {
      check_bound_message(_header, _payload, _retention);
      const auto& retained = _retention->_binding._codec;
      if (!retained)
      {
        detail::runtime_fail(ErrorCode::UnsupportedPolicy, "message.format", "Binary decoding requires the Binary payload format");
      }
      if (!retained->same_layout(codec))
      {
        detail::runtime_fail(ErrorCode::SchemaConflict, "message.codec", "Codec differs from the exact retained schema definitions");
      }
      return codec.decode(_payload, maxPooledTextBytes);
    }
    catch (...)
    {
      return detail::runtime_caught_error();
    }
  }

  MessageView Message::view() const & noexcept
  {
    MessageView result{_header, _payload};
    result._retention = _retention;
    return result;
  }

  MessageContext Delivery::context() const noexcept
  {
    return {_message._header, false};
  }
} // namespace angaria

namespace angaria::detail
{
  Result<MessageView> MessageAccess::bind(MessageHeader header, std::span<const std::byte> payload,
                                           SessionId session, BinaryPayloadCodec codec)
  {
    const PayloadBinding binding{codec.schema(), 0, PayloadProfile::FixedBinary, PayloadFormat::Binary,
                                 codec.payload_size(), std::move(codec)};
    return bind(std::move(header), payload, session, binding);
  }

  Result<MessageView> MessageAccess::bind(MessageHeader header, std::span<const std::byte> payload,
                                           SessionId session, const PayloadBinding& binding)
  {
    try
    {
      if (session == SessionId{} || binding._schema._type == MessageType::Invalid || binding._schema._version == 0)
      {
        runtime_fail(ErrorCode::InvalidState, "message.context", "Binding requires a Session and an exact resolved schema");
      }
      if (binding._codec && binding._codec->uses_text_pools() && binding._codec->pool_session() != session)
      {
        runtime_fail(ErrorCode::SchemaConflict, "message.pool_session", "Binding requires text pools from the exact Session");
      }
      MessageView result{std::move(header), payload};
      result._retention = std::make_shared<const MessageRetention>(session, binding);
      check_bound_message(result._header, result._payload, result._retention);
      return result;
    }
    catch (...)
    {
      return runtime_caught_error();
    }
  }

  MessageView MessageAccess::borrow_checked(MessageHeader header, std::span<const std::byte> payload,
      const std::shared_ptr<const MessageRetention>& retention) noexcept
  {
    MessageView result{std::move(header), payload};
    result._retention = retention;
    return result;
  }
} // namespace angaria::detail
