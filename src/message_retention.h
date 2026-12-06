#pragma once

#include "angaria/message.h"
#include "payload_binding.h"

namespace angaria::detail
{
  // Retain the exact schema independently of Session handles and delivery pins.
  class MessageRetention
  {
  public:
    MessageRetention(SessionId session, const PayloadBinding& binding)
        : _session(session), _binding(binding)
    {
    }

    SessionId _session;
    PayloadBinding _binding;
  };

  struct MessageAccess
  {
    // The native receiver supplies authenticated Session/schema context. This
    // private binding does not take ownership of the borrowed payload bytes.
    static Result<MessageView> bind(MessageHeader header, std::span<const std::byte> payload,
                                      SessionId session, BinaryPayloadCodec codec);
    static Result<MessageView> bind(MessageHeader header, std::span<const std::byte> payload,
                                      SessionId session, const PayloadBinding& binding);
    static MessageView borrow_checked(MessageHeader header, std::span<const std::byte> payload,
                                      const std::shared_ptr<const MessageRetention>& retention) noexcept;
  };
} // namespace angaria::detail
