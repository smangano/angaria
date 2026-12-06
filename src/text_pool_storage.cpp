#include "text_pool_storage.h"

#include "angaria/detail/byte_operations.h"
#include "angaria/detail/checked_arithmetic.h"
#include "angaria/detail/utf8.h"
#include "coordination_descriptor.h"
#include "native_atomic.h"
#include "native_file.h"
#include "native_file_state.h"
#include "runtime_state.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include <fcntl.h>
#include <sys/file.h>

namespace angaria::detail
{
  namespace
  {
    constexpr std::string_view pool_name = "text-pools.ang";
    constexpr std::array pool_magic{std::byte{'A'}, std::byte{'N'}, std::byte{'G'}, std::byte{'P'},
                                    std::byte{'O'}, std::byte{'O'}, std::byte{'L'}, std::byte{'1'}};
    constexpr std::size_t header_bytes = 4096;
    constexpr std::size_t symbol_count_word = 64;
    constexpr std::size_t string_tail_word = 128;
    constexpr std::size_t symbol_character_limit = 64;
    constexpr std::size_t symbol_text_bytes = 4 * symbol_character_limit;
    constexpr std::size_t entry_header_bytes = 8;
    constexpr std::size_t symbol_slot_bytes = entry_header_bytes + symbol_text_bytes;

    enum class PoolKind { Symbol, String };

    struct PoolEntry
    {
      std::string_view _text;
      std::size_t _characters{};
    };

    struct PoolIndex
    {
      std::uint64_t _scanned{};
      std::vector<PoolEntry> _entries;
      std::unordered_map<std::string_view, std::uint64_t> _byText;
    };

    std::uint64_t strings_begin(const CapacityLimits& limits) noexcept
    {
      return header_bytes + std::uint64_t{limits._symbols} * symbol_slot_bytes;
    }

    std::uint64_t file_extent(const CapacityLimits& limits)
    {
      const auto extent = checked_add(strings_begin(limits), limits._stringPoolBytes);
      if (!extent || *extent > mapped::max_log_bytes || !fits_host_size(*extent))
      {
        runtime_fail(ErrorCode::CapacityExceeded, "text_pools.capacity", "Configured text pools exceed native mapping limits");
      }
      return *extent;
    }

    bool enabled(const CapacityLimits& limits) noexcept
    {
      return limits._symbols != 0 || limits._stringPoolBytes != 0;
    }

    void corrupt(const char* message)
    {
      runtime_fail(ErrorCode::IoError, "text_pools.storage", message);
    }

    std::optional<std::uint64_t> string_extent(std::uint64_t textBytes) noexcept
    {
      const auto bytes = checked_add(textBytes, entry_header_bytes);
      return bytes ? checked_align(*bytes, 8) : std::nullopt;
    }

    std::array<std::byte, header_bytes> initial_header(SessionId session, const CapacityLimits& limits)
    {
      std::array<std::byte, header_bytes> bytes{};
      std::ranges::copy(pool_magic, bytes.begin());
      write_unsigned_le<std::uint64_t>(bytes, 8, 1);
      write_unsigned_le(bytes, 16, session._high);
      write_unsigned_le(bytes, 24, session._low);
      write_unsigned_le(bytes, 32, limits._symbols);
      write_unsigned_le(bytes, 40, limits._stringPoolBytes);
      return bytes;
    }

    void verify_header(std::span<const std::byte> storage, SessionId session, const CapacityLimits& limits)
    {
      const auto expected = initial_header(session, limits);
      if (!std::ranges::equal(storage.first(symbol_count_word), std::span{expected}.first(symbol_count_word)) ||
          !all_zero(storage.subspan(symbol_count_word + 8, string_tail_word - symbol_count_word - 8)) ||
          !all_zero(storage.subspan(string_tail_word + 8, header_bytes - string_tail_word - 8)))
      {
        corrupt("Text pool header is incompatible with the Session or contains noncanonical bytes");
      }
    }

    std::string_view text_view(std::span<const std::byte> bytes)
    {
      return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
    }

    void index_entry(PoolIndex& index, PoolEntry entry, std::uint64_t mark)
    {
      const auto reference = std::uint64_t{index._entries.size()} + 1;
      const auto [position, added] = index._byText.emplace(entry._text, reference);
      if (!added)
      {
        corrupt("Committed text pool contains a duplicate encoding");
      }
      try
      {
        index._entries.push_back(entry);
      }
      catch (...)
      {
        index._byText.erase(position);
        throw;
      }
      index._scanned = mark;
    }

    template<typename Value, typename Function>
    Result<Value> protect(Function&& operation)
    {
      try
      {
        return operation();
      }
      catch (...)
      {
        return runtime_caught_error();
      }
    }
  }

  struct TextPoolState
  {
    SessionId _session;
    CapacityLimits _limits;
    std::filesystem::path _path;
    bool _writable{};
    mapped::ProcessToken _process;
    mapped::NativeFile _file;
    mapped::FileIdentity _identity;
    mapped::MappedRegion _readRegion;
    mapped::MappedRegion _writeHeader;
    std::span<const std::byte> _bytes;
    std::optional<mapped::AtomicReadWord> _readSymbols;
    std::optional<mapped::AtomicReadWord> _readStrings;
    std::optional<mapped::AtomicWord> _writeSymbols;
    std::optional<mapped::AtomicWord> _writeStrings;
    // Cached views borrow immutable mapped bytes. Only appends need a native
    // gate. Older values remain readable across appends and Task restarts.
    std::shared_mutex _mutex;
    PoolIndex _symbols;
    PoolIndex _strings;

    std::uint64_t committed_mark(PoolKind kind) const
    {
      const bool symbol = kind == PoolKind::Symbol;
      const auto& word = symbol ? _readSymbols : _readStrings;
      const auto mark = word ? word->load_acquire() : 0;
      if ((symbol && mark > _limits._symbols) ||
          (!symbol && (mark > _limits._stringPoolBytes || mark % 8 != 0)))
      {
        corrupt("Text pool committed extent exceeds its configured limits");
      }
      return mark;
    }

    PoolIndex& index(PoolKind kind) noexcept
    {
      return kind == PoolKind::Symbol ? _symbols : _strings;
    }

    void refresh(PoolKind kind)
    {
      auto& cached = index(kind);
      const auto mark = committed_mark(kind);
      if (mark < cached._scanned)
      {
        corrupt("Text pool committed extent moved backwards");
      }
      while (cached._scanned < mark)
      {
        if (kind == PoolKind::Symbol)
        {
          const auto begin = header_bytes + cached._scanned * symbol_slot_bytes;
          const auto slot = _bytes.subspan(static_cast<std::size_t>(begin), symbol_slot_bytes);
          const auto length = read_unsigned_le<std::uint32_t>(slot, 0);
          const auto recordedCharacters = read_unsigned_le<std::uint32_t>(slot, 4);
          if (length > symbol_text_bytes || recordedCharacters > symbol_character_limit)
          {
            corrupt("Committed symbol length exceeds the slot or character limit");
          }
          const auto text = text_view(slot.subspan(entry_header_bytes, length));
          const auto characters = utf8_scalar_count(text);
          if (!characters || *characters != recordedCharacters || !all_zero(slot.subspan(entry_header_bytes + length)))
          {
            corrupt("Committed symbol contains invalid UTF-8, length metadata, or padding");
          }
          index_entry(cached, {text, *characters}, cached._scanned + 1);
        }
        else
        {
          const auto begin = strings_begin(_limits) + cached._scanned;
          const auto available = mark - cached._scanned;
          if (available < entry_header_bytes)
          {
            corrupt("Committed string entry header is truncated");
          }
          const auto record = _bytes.subspan(static_cast<std::size_t>(begin), static_cast<std::size_t>(available));
          const auto length = read_unsigned_le<std::uint64_t>(record, 0);
          const auto extent = string_extent(length);
          if (!extent || *extent > available)
          {
            corrupt("Committed string entry exceeds the published extent");
          }
          const auto text = text_view(record.subspan(entry_header_bytes, static_cast<std::size_t>(length)));
          const auto end = entry_header_bytes + static_cast<std::size_t>(length);
          if (!utf8_scalar_count(text) || !all_zero(record.subspan(end, static_cast<std::size_t>(*extent) - end)))
          {
            corrupt("Committed string contains invalid UTF-8 or padding");
          }
          index_entry(cached, {text, 0}, cached._scanned + *extent);
        }
      }
    }
  };

  namespace
  {
    TextPoolState& check_state(const std::shared_ptr<TextPoolState>& state)
    {
      if (!state)
      {
        runtime_fail(ErrorCode::InvalidState, "text_pools", "Text pool handle is moved-from");
      }
      if (!mapped::owns_process(state->_process))
      {
        runtime_fail(ErrorCode::WrongOwner, "text_pools", "Text pool handles require exec after fork");
      }
      return *state;
    }

    template <typename Function>
    auto read_index(TextPoolState& state, PoolKind kind, Function&& read)
    {
      {
        const std::shared_lock lock(state._mutex);
        if (state.committed_mark(kind) == state.index(kind)._scanned)
        {
          return read(state.index(kind));
        }
      }
      const std::unique_lock lock(state._mutex);
      state.refresh(kind);
      return read(state.index(kind));
    }

    std::optional<std::uint64_t> lookup(const PoolIndex& index, std::string_view text)
    {
      const auto position = index._byText.find(text);
      return position == index._byText.end() ? std::nullopt : std::optional{position->second};
    }

    std::uint64_t find_text(TextPoolState& state, PoolKind kind, std::string_view text)
    {
      const auto reference = read_index(state, kind, [&](const auto& index) { return lookup(index, text); });
      if (!reference)
      {
        runtime_fail(ErrorCode::NotFound, "text_pools.lookup", "Text has no committed reference in this pool");
      }
      return *reference;
    }

    PoolEntry find_entry(TextPoolState& state, PoolKind kind, SessionId session, std::uint64_t reference)
    {
      if (session != state._session || reference == 0)
      {
        runtime_fail(ErrorCode::InvalidArgument, "text_pools.reference", "Reference is zero or belongs to another Session");
      }
      return read_index(state, kind, [&](const auto& index)
      {
        if (reference > index._entries.size())
        {
          runtime_fail(ErrorCode::NotFound, "text_pools.reference", "Reference was never committed in this pool");
        }
        return index._entries[static_cast<std::size_t>(reference - 1)];
      });
    }

    std::uint64_t intern_text(TextPoolState& state, PoolKind kind, std::string_view text)
    {
      if (!state._writable)
      {
        runtime_fail(ErrorCode::ReadOnlyRegistry, "text_pools", "This text pool handle is read-only");
      }
      const bool symbol = kind == PoolKind::Symbol;
      const auto extent = symbol ? std::optional<std::uint64_t>{symbol_slot_bytes} : string_extent(text.size());
      if ((symbol && state._limits._symbols == 0) ||
          (!symbol && (!extent || *extent > state._limits._stringPoolBytes)))
      {
        runtime_fail(ErrorCode::CapacityExceeded, "text_pools.capacity", "The configured pool cannot hold this value");
      }
      if (symbol && text.size() > symbol_text_bytes)
      {
        runtime_fail(ErrorCode::InvalidArgument, "text_pools.text", "Symbols allow up to 64 Unicode scalar values");
      }
      const auto characters = utf8_scalar_count(text);
      if (!characters || (symbol && *characters > symbol_character_limit))
      {
        runtime_fail(ErrorCode::InvalidArgument, "text_pools.text", "Text must be valid UTF-8 and symbols allow up to 64 Unicode scalar values");
      }
      if (const auto known = read_index(state, kind, [&](const auto& index) { return lookup(index, text); }))
      {
        return *known;
      }
      // Every writer opens a distinct, fork-managed file description. Closing
      // releases its native lock even if the writing process dies. Readers
      // sample the committed counter and never wait for this writer gate.
      const auto gate = runtime_value(mapped::open_coordination(AT_FDCWD, state._path, state._path, false));
      if (gate->_identity != state._identity)
      {
        corrupt("Native text pool inode changed before interning");
      }
      if (mapped::lock_coordination(gate->_fd, LOCK_EX) == -1)
      {
        throw RuntimeFailure{mapped::native_io_error(state._path, "lock text pools", errno)};
      }
      const std::unique_lock lock(state._mutex);
      state.refresh(kind);
      auto& index = state.index(kind);
      if (const auto known = lookup(index, text))
      {
        return *known;
      }
      const auto reference = std::uint64_t{index._entries.size()} + 1;
      const auto textBytes = std::as_bytes(std::span{text.data(), text.size()});
      if (symbol)
      {
        if (reference > state._limits._symbols)
        {
          runtime_fail(ErrorCode::CapacityExceeded, "text_pools.capacity", "The symbol pool is full");
        }
        std::array<std::byte, symbol_slot_bytes> slot{};
        write_unsigned_le(slot, 0, static_cast<std::uint32_t>(text.size()));
        write_unsigned_le(slot, 4, static_cast<std::uint32_t>(*characters));
        std::ranges::copy(textBytes, slot.begin() + entry_header_bytes);
        runtime_value(state._file.write_exact(header_bytes + index._scanned * symbol_slot_bytes, slot));
        state._writeSymbols->publish_control(reference);
      }
      else
      {
        if (*extent > state._limits._stringPoolBytes - index._scanned)
        {
          runtime_fail(ErrorCode::CapacityExceeded, "text_pools.capacity", "The string pool is full");
        }
        std::vector<std::byte> record(static_cast<std::size_t>(*extent));
        write_unsigned_le(record, 0, static_cast<std::uint64_t>(text.size()));
        std::ranges::copy(textBytes, record.begin() + entry_header_bytes);
        runtime_value(state._file.write_exact(strings_begin(state._limits) + index._scanned, record));
        state._writeStrings->publish_control(index._scanned + *extent);
      }
      // The next access indexes the new immutable entry from its committed
      // extent. No allocation or I/O can fail after publication on this path.
      return reference;
    }

    PoolEntry checked_entry(TextPoolState& state, PoolKind kind, SessionId session, std::uint64_t reference,
                            std::uint64_t fieldLimit)
    {
      const auto entry = find_entry(state, kind, session, reference);
      const auto units = kind == PoolKind::Symbol ? entry._characters : entry._text.size();
      if (units > fieldLimit)
      {
        runtime_fail(ErrorCode::InvalidArgument, "text_pools.reference", "Referenced text exceeds the Field limit");
      }
      return entry;
    }

    std::string copy_entry(PoolEntry entry, std::uint64_t remainingBytes)
    {
      if (entry._text.size() > remainingBytes)
      {
        runtime_fail(ErrorCode::CapacityExceeded, "text_pools.capacity", "Referenced text exceeds the remaining decode budget");
      }
      return std::string{entry._text};
    }
  }

  OperationResult TextPoolAccess::create(const std::filesystem::path& directory, SessionId session,
                                         const CapacityLimits& limits)
  {
    return protect<std::monostate>([&]
    {
      if (enabled(limits))
      {
        const auto extent = file_extent(limits);
        auto file = runtime_value(mapped::NativeFile::create_exclusive(directory / pool_name, extent));
        runtime_value(file.resize(extent));
        const auto header = initial_header(session, limits);
        runtime_value(file.write_exact(0, header));
      }
      return std::monostate{};
    });
  }

  Result<TextPools> TextPoolAccess::open(const std::filesystem::path& directory, SessionId session,
                                         const CapacityLimits& limits, bool writable)
  {
    return protect<TextPools>([&]
    {
      auto state = std::make_shared<TextPoolState>();
      state->_session = session;
      state->_limits = limits;
      state->_path = directory / pool_name;
      state->_writable = writable;
      state->_process = runtime_value(mapped::bind_process_token(state->_path));
      if (enabled(limits))
      {
        const auto extent = file_extent(limits);
        const auto mode = writable ? mapped::FileAccess::ReadWrite : mapped::FileAccess::ReadOnly;
        state->_file = runtime_value(mapped::NativeFile::open_existing(state->_path, mode, extent));
        state->_identity = runtime_value(state->_file.identity());
        if (runtime_value(state->_file.size()) != extent)
        {
          corrupt("Native text pool file size disagrees with configured capacities");
        }
        state->_readRegion = runtime_value(state->_file.map_read_only(0, extent));
        state->_bytes = runtime_value(state->_readRegion.bytes());
        verify_header(state->_bytes, session, limits);
        state->_readSymbols = runtime_value(mapped::AtomicReadWord::bind(state->_bytes, symbol_count_word));
        state->_readStrings = runtime_value(mapped::AtomicReadWord::bind(state->_bytes, string_tail_word));
        (void)state->committed_mark(PoolKind::Symbol);
        (void)state->committed_mark(PoolKind::String);
        if (writable)
        {
          state->_writeHeader = runtime_value(state->_file.map_read_write(0, header_bytes));
          const auto header = runtime_value(state->_writeHeader.writable_bytes());
          state->_writeSymbols = runtime_value(mapped::AtomicWord::bind(header, symbol_count_word));
          state->_writeStrings = runtime_value(mapped::AtomicWord::bind(header, string_tail_word));
        }
      }
      return TextPools{std::move(state)};
    });
  }
  // Keep fallible text lookup outside the scalar writer's stack frame.
  std::uint32_t TextPoolAccess::require_symbol_ordinal(const TextPools& pools, std::string_view text)
  {
    return runtime_value(pools.find_symbol(text))._value;
  }

  std::uint64_t TextPoolAccess::require_string_ordinal(const TextPools& pools, std::string_view text)
  {
    return runtime_value(pools.find_string(text))._value;
  }

  // Keep pooled reference errors outside the scalar validator's stack frame.
  void TextPoolAccess::require_valid_symbol_ordinal(const TextPools& pools, std::uint32_t ordinal,
                                                  std::uint32_t maxCharacters)
  {
    runtime_value(pools.validate_symbol({pools.session(), ordinal}, maxCharacters));
  }

  void TextPoolAccess::require_valid_string_ordinal(const TextPools& pools, std::uint64_t ordinal,
                                                  std::uint32_t maxBytes)
  {
    runtime_value(pools.validate_string({pools.session(), ordinal}, maxBytes));
  }

  std::string_view TextPoolAccess::symbol_text(const TextPools& pools, std::uint32_t ordinal,
                                                std::uint32_t maxCharacters)
  {
    auto& state = check_state(pools._state);
    return checked_entry(state, PoolKind::Symbol, state._session, ordinal, maxCharacters)._text;
  }

  std::string_view TextPoolAccess::string_text(const TextPools& pools, std::uint64_t ordinal, std::uint32_t maxBytes)
  {
    auto& state = check_state(pools._state);
    return checked_entry(state, PoolKind::String, state._session, ordinal, maxBytes)._text;
  }
}

namespace angaria
{
  TextPools::TextPools(std::shared_ptr<detail::TextPoolState> state) noexcept : _state(std::move(state))
  {
  }

  SessionId TextPools::session() const noexcept
  {
    return _state ? _state->_session : SessionId{};
  }

  bool TextPools::writable() const noexcept
  {
    return _state && _state->_writable;
  }

  Result<SymbolReference> TextPools::intern_symbol(std::string_view text)
  {
    return detail::protect<SymbolReference>([&]
    {
      auto& state = detail::check_state(_state);
      return SymbolReference{state._session, static_cast<std::uint32_t>(detail::intern_text(state, detail::PoolKind::Symbol, text))};
    });
  }

  Result<StringReference> TextPools::intern_string(std::string_view text)
  {
    return detail::protect<StringReference>([&]
    {
      auto& state = detail::check_state(_state);
      return StringReference{state._session, detail::intern_text(state, detail::PoolKind::String, text)};
    });
  }

  Result<SymbolReference> TextPools::find_symbol(std::string_view text) const
  {
    return detail::protect<SymbolReference>([&]
    {
      auto& state = detail::check_state(_state);
      return SymbolReference{state._session, static_cast<std::uint32_t>(detail::find_text(state, detail::PoolKind::Symbol, text))};
    });
  }

  Result<StringReference> TextPools::find_string(std::string_view text) const
  {
    return detail::protect<StringReference>([&]
    {
      auto& state = detail::check_state(_state);
      return StringReference{state._session, detail::find_text(state, detail::PoolKind::String, text)};
    });
  }

  Result<std::string> TextPools::resolve_symbol(SymbolReference reference, std::uint32_t maxCharacters,
                                                std::uint64_t remainingBytes) const
  {
    return detail::protect<std::string>([&]
    {
      auto& state = detail::check_state(_state);
      return detail::copy_entry(detail::checked_entry(state, detail::PoolKind::Symbol, reference._session,
                                                        reference._value, maxCharacters), remainingBytes);
    });
  }

  Result<std::string> TextPools::resolve_string(StringReference reference, std::uint64_t maxBytes,
                                                std::uint64_t remainingBytes) const
  {
    return detail::protect<std::string>([&]
    {
      auto& state = detail::check_state(_state);
      return detail::copy_entry(detail::checked_entry(state, detail::PoolKind::String, reference._session,
                                                        reference._value, maxBytes), remainingBytes);
    });
  }

  OperationResult TextPools::validate_symbol(SymbolReference reference, std::uint32_t maxCharacters) const
  {
    return detail::protect<std::monostate>([&]
    {
      auto& state = detail::check_state(_state);
      (void)detail::checked_entry(state, detail::PoolKind::Symbol, reference._session, reference._value, maxCharacters);
      return std::monostate{};
    });
  }

  OperationResult TextPools::validate_string(StringReference reference, std::uint64_t maxBytes) const
  {
    return detail::protect<std::monostate>([&]
    {
      auto& state = detail::check_state(_state);
      (void)detail::checked_entry(state, detail::PoolKind::String, reference._session, reference._value, maxBytes);
      return std::monostate{};
    });
  }

  Result<TextPoolUsage> TextPools::usage() const
  {
    return detail::protect<TextPoolUsage>([&]
    {
      auto& state = detail::check_state(_state);
      const auto symbols = detail::read_index(state, detail::PoolKind::Symbol, [](const auto& index)
      {
        return static_cast<std::uint32_t>(index._entries.size());
      });
      const auto [strings, bytes] = detail::read_index(state, detail::PoolKind::String, [](const auto& index)
      {
        return std::pair{std::uint64_t{index._entries.size()}, index._scanned};
      });
      return TextPoolUsage{symbols, state._limits._symbols, strings, bytes, state._limits._stringPoolBytes};
    });
  }
}
