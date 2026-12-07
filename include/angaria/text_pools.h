#pragma once

#include "angaria/identities.h"
#include "angaria/results.h"

#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <string_view>

namespace angaria
{
  namespace detail
  {
    struct TextPoolState;
    struct TextPoolAccess;
  }

  struct SymbolReference
  {
    SessionId _session{};
    std::uint32_t _value{};

    bool operator==(const SymbolReference&) const = default;
  };

  struct StringReference
  {
    SessionId _session{};
    std::uint64_t _value{};

    bool operator==(const StringReference&) const = default;
  };

  struct TextPoolUsage
  {
    std::uint32_t _symbols{};
    std::uint32_t _symbolLimit{};
    std::uint64_t _strings{};
    std::uint64_t _stringBytes{};
    std::uint64_t _stringByteLimit{};

    bool operator==(const TextPoolUsage&) const = default;
  };

  // Copyable access to the immutable, Session-lifetime text namespace. A
  // successful intern publishes stable text before returning its reference.
  class TextPools
  {
  public:
    SessionId session() const noexcept;
    bool writable() const noexcept;

    Result<SymbolReference> intern_symbol(std::string_view text);
    Result<StringReference> intern_string(std::string_view text);
    Result<SymbolReference> find_symbol(std::string_view text) const;
    Result<StringReference> find_string(std::string_view text) const;
    Result<std::string> resolve_symbol(SymbolReference reference, std::uint32_t maxCharacters = 64,
                                      std::uint64_t remainingBytes = std::numeric_limits<std::uint64_t>::max()) const;
    Result<std::string> resolve_string(StringReference reference,
                                      std::uint64_t maxBytes = std::numeric_limits<std::uint64_t>::max(),
                                      std::uint64_t remainingBytes = std::numeric_limits<std::uint64_t>::max()) const;
    OperationResult validate_symbol(SymbolReference reference, std::uint32_t maxCharacters = 64) const;
    OperationResult validate_string(StringReference reference,
                                    std::uint64_t maxBytes = std::numeric_limits<std::uint64_t>::max()) const;
    Result<TextPoolUsage> usage() const;

  private:
    friend struct detail::TextPoolAccess;
    explicit TextPools(std::shared_ptr<detail::TextPoolState> state) noexcept;
    std::shared_ptr<detail::TextPoolState> _state;
  };
}
