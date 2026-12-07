#pragma once

#include "ipc_comparison_support.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace angaria::benchmarks
{
  enum class TextPayloadFixture
  {
    None,
    Fix,
    Json
  };

  // The compact FIX heartbeat keeps all required session fields and a unique
  // seven-digit message sequence. The larger frames fill the TestReqID field.
  inline bool text_fixture_size(std::uint64_t bytes)
  {
    return bytes == 72 || bytes == 256 || bytes == 512 || bytes == 1024;
  }

  inline std::string fix_fixture(std::size_t bytes, std::uint64_t sequence)
  {
    constexpr std::string_view begin{"8=FIX.4.4\x01"};
    constexpr std::string_view checksumPrefix{"10="};
    constexpr std::size_t envelopeBytes = begin.size() + 3 + checksumPrefix.size() + 4;
    const auto bodyLength = bytes - envelopeBytes - std::to_string(bytes - envelopeBytes).size();
    const auto sequenceText = std::to_string(sequence);
    std::string body{"35=0\x01" "49=SEND\x01" "56=T\x01" "34="};
    body.append(7 - sequenceText.size(), '0');
    body += sequenceText;
    body += "\x01" "52=20261206-22:00:00\x01";
    if (body.size() < bodyLength)
    {
      const auto padding = bodyLength - body.size() - 5;
      body += "112=";
      body.append(padding, 'X');
      body += '\x01';
    }
    std::string message{begin};
    message += "9=" + std::to_string(body.size()) + '\x01' + body;
    unsigned checksum = 0;
    for (const unsigned char character : message)
    {
      checksum += character;
    }
    const auto checksumText = std::to_string(checksum % 256);
    message += checksumPrefix;
    message.append(3 - checksumText.size(), '0');
    message += checksumText;
    message += '\x01';
    return message;
  }

  inline std::string json_fixture(std::size_t bytes, std::uint64_t sequence)
  {
    std::string message = "{\"seq\":" + std::to_string(sequence) + ",\"event\":\"heartbeat\",\"text\":\"";
    message.append(bytes - message.size() - 2, 'X');
    message += "\"}";
    return message;
  }

  // Prepare both the application bytes and their digests before READY. Exact
  // receive-side byte comparison still proves that the send data got through.
  class TextPayloads
  {
  public:
    TextPayloads(TextPayloadFixture fixture, std::size_t bytes, std::uint64_t count)
      : _bytesPerPayload(bytes), _payloads(bytes * count), _hashes(count)
    {
      auto storage = std::span<std::byte>{_payloads};
      for (std::uint64_t sequence = 1; sequence <= count; ++sequence)
      {
        const auto message = fixture == TextPayloadFixture::Fix ? fix_fixture(bytes, sequence) :
            json_fixture(bytes, sequence);
        const auto data = std::as_bytes(std::span{message.data(), message.size()});
        require(data.size() == bytes, "Unexpected FIX or JSON fixture length");
        const auto payload = storage.subspan((sequence - 1) * bytes, bytes);
        std::copy(data.begin(), data.end(), payload.begin());
        _hashes[sequence - 1] = ipc::payload_hash(payload);
      }
    }

    std::span<const std::byte> payload(std::uint64_t sequence) const
    {
      return std::span<const std::byte>{_payloads}.subspan((sequence - 1) * _bytesPerPayload, _bytesPerPayload);
    }

    std::uint64_t hash(std::uint64_t sequence) const
    {
      return _hashes[sequence - 1];
    }

  private:
    std::size_t _bytesPerPayload;
    std::vector<std::byte> _payloads;
    std::vector<std::uint64_t> _hashes;
  };
}
