// Public Session-scoped text interning tests. The worker interruption and
// header-replacement cases deliberately manipulate private native storage.
#include "angaria/runtime.h"
#include "native_process.h"
#include "result_assertions.h"
#include "text_pool_storage.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <system_error>

namespace
{
  using namespace angaria;
  using test_support::expect_error;
  using test_support::require_value;
  namespace fs = std::filesystem;

  class TextPoolsTest : public testing::Test
  {
  protected:
    void SetUp() override
    {
      auto pattern = (fs::temp_directory_path() / "angaria-text-pools-XXXXXX").string();
      ASSERT_NE(::mkdtemp(pattern.data()), nullptr);
      _root = pattern;
    }

    void TearDown() override
    {
      std::error_code ignored;
      fs::remove_all(_root, ignored);
    }

    CreatedSession create(std::uint32_t symbols = 2, std::uint64_t bytes = 24,
                          std::string name = "test") const
    {
      SessionOptions options;
      options._name = "Text pools";
      options._directory = _root / name;
      options._maxLogBytes = 1024 * 1024;
      options._limits = CapacityLimits::empty().tasks(1).symbols(symbols).string_pool_bytes(bytes);
      TaskDescriptor creator;
      creator._name = "Creator";
      return require_value(Session::create(options, creator));
    }

    fs::path _root;
  };

  TEST_F(TextPoolsTest, ResolvesExactUtf8BytesWithinIndependentLimits)
  {
    auto created = create();
    auto pools = require_value(created._session.text_pools());
    const std::string grin = "\xf0\x9f\x98\x80";
    const std::string text{"a\0b", 3};
    std::string longSymbol;
    for (std::size_t index = 0; index != 64; ++index)
    {
      longSymbol += grin;
    }
    const auto symbol = require_value(pools.intern_symbol(longSymbol));
    EXPECT_EQ(symbol._value, 1u);
    EXPECT_EQ(require_value(pools.resolve_symbol(symbol)), longSymbol);
    expect_error(pools.resolve_symbol(symbol, 63), ErrorCode::InvalidArgument);
    expect_error(pools.resolve_symbol(symbol, 64, 255), ErrorCode::CapacityExceeded);
    expect_error(pools.intern_symbol(longSymbol + grin), ErrorCode::InvalidArgument);
    expect_error(pools.intern_symbol("\xed\xa0\x80"), ErrorCode::InvalidArgument);
    const auto nullSymbol = require_value(pools.intern_symbol(text));
    EXPECT_EQ(require_value(pools.resolve_symbol(nullSymbol)), text);
    expect_error(pools.intern_symbol("extra"), ErrorCode::CapacityExceeded);
    EXPECT_EQ(require_value(pools.intern_symbol(longSymbol)), symbol);
    EXPECT_EQ(require_value(pools.find_symbol(longSymbol)), symbol);

    // The 24-byte reservation fits a 16-byte entry and the 8-byte empty entry.
    // Exhausted pools still return the existing reference for duplicate text.
    const auto string = require_value(pools.intern_string(text));
    const auto empty = require_value(pools.intern_string(""));
    EXPECT_EQ(string._value, 1u);
    EXPECT_EQ(empty._value, 2u);
    EXPECT_EQ(require_value(pools.resolve_string(string)), text);
    EXPECT_EQ(require_value(pools.resolve_string(empty)), "");
    EXPECT_EQ(require_value(pools.intern_string(text)), string);
    EXPECT_EQ(require_value(pools.find_string(text)), string);
    expect_error(pools.intern_string("extra"), ErrorCode::CapacityExceeded);
    expect_error(pools.intern_string("\xf4\x90\x80\x80"), ErrorCode::InvalidArgument);
    expect_error(pools.resolve_string(string, 2), ErrorCode::InvalidArgument);
    expect_error(pools.resolve_string(string, 3, 2), ErrorCode::CapacityExceeded);
    expect_error(pools.find_string("missing"), ErrorCode::NotFound);
    expect_error(pools.resolve_string({created._session.identity(), 3}), ErrorCode::NotFound);
    expect_error(pools.resolve_string({created._session.identity(), 0}), ErrorCode::InvalidArgument);
    EXPECT_EQ(require_value(pools.usage()), (TextPoolUsage{2, 2, 2, 24, 24}));
  }

  TEST_F(TextPoolsTest, ReadersRefreshAcrossHandlesAndRejectReferencesFromAnotherSession)
  {
    SymbolReference symbol;
    StringReference string;
    {
      auto created = create();
      auto pools = require_value(created._session.text_pools());
      symbol = require_value(pools.intern_symbol("one"));
      string = require_value(pools.intern_string("two"));
    }
    auto session = require_value(Session::attach(_root / "test"));
    auto writer = require_value(session.text_pools());
    auto reader = require_value(detail::TextPoolAccess::open(_root / "test", session.identity(),
        CapacityLimits::empty().symbols(2).string_pool_bytes(24), false));
    EXPECT_FALSE(reader.writable());
    EXPECT_EQ(require_value(reader.resolve_symbol(symbol)), "one");
    EXPECT_EQ(require_value(reader.resolve_string(string)), "two");
    expect_error(reader.intern_symbol("one"), ErrorCode::ReadOnlyRegistry);
    const auto later = require_value(writer.intern_symbol("later"));
    EXPECT_EQ(require_value(reader.resolve_symbol(later)), "later");

    auto other = create(2, 24, "other");
    auto otherPools = require_value(other._session.text_pools());
    EXPECT_EQ(require_value(otherPools.intern_symbol("replacement"))._value, symbol._value);
    expect_error(otherPools.resolve_symbol(symbol), ErrorCode::InvalidArgument);
    expect_error(otherPools.resolve_string(string), ErrorCode::InvalidArgument);
  }

  TEST_F(TextPoolsTest, ZeroCapacitiesLeaveNoSidecarAndTheOtherPoolCanBeEnabled)
  {
    auto created = create(0, 0);
    auto disabled = require_value(created._session.text_pools());
    EXPECT_FALSE(fs::exists(_root / "test" / "text-pools.ang"));
    EXPECT_EQ(require_value(disabled.usage()), TextPoolUsage{});
    expect_error(disabled.intern_symbol("word"), ErrorCode::CapacityExceeded);
    expect_error(disabled.intern_string(""), ErrorCode::CapacityExceeded);

    auto symbolOnly = create(1, 0, "symbol-only");
    auto symbols = require_value(symbolOnly._session.text_pools());
    EXPECT_EQ(require_value(symbols.intern_symbol("word"))._value, 1);
    expect_error(symbols.intern_string("word"), ErrorCode::CapacityExceeded);
  }

  TEST_F(TextPoolsTest, RejectsSidecarFromAnotherSession)
  {
    auto created = create();
    auto other = create(2, 24, "other");
    // Copy a well-formed, same-capacity image with a different Session identity.
    fs::copy_file(_root / "other" / "text-pools.ang", _root / "test" / "text-pools.ang",
                  fs::copy_options::overwrite_existing);
    expect_error(created._session.text_pools(), ErrorCode::IoError);
  }

#ifdef ANGARIA_TEXT_POOL_WORKER
  TEST_F(TextPoolsTest, ConcurrentProcessesPublishOneReferencePerExactValue)
  {
    auto created = create();
    auto pools = require_value(created._session.text_pools());
    EXPECT_EQ(require_value(pools.usage())._symbols, 0);
    const auto path = (_root / "test").string();
    test_support::NativeProcess first({ANGARIA_TEXT_POOL_WORKER, path, "intern"});
    test_support::NativeProcess second({ANGARIA_TEXT_POOL_WORKER, path, "intern"});
    first.expect('R');
    second.expect('R');
    first.proceed();
    second.proceed();
    EXPECT_EQ(first.receive<std::uint64_t>(), 1);
    EXPECT_EQ(first.receive<std::uint64_t>(), 1);
    EXPECT_EQ(second.receive<std::uint64_t>(), 1);
    EXPECT_EQ(second.receive<std::uint64_t>(), 1);
    first.wait_success();
    second.wait_success();
    EXPECT_EQ(require_value(pools.resolve_symbol({created._session.identity(), 1})), "repeat");
    EXPECT_EQ(require_value(pools.resolve_string({created._session.identity(), 1})), "repeat");
    EXPECT_EQ(require_value(pools.usage()), (TextPoolUsage{1, 2, 1, 16, 24}));
  }

  TEST_F(TextPoolsTest, ProcessDeathWithStagedBytesLeavesBothReferencesUnpublished)
  {
    auto created = create();
    auto pools = require_value(created._session.text_pools());
    test_support::NativeProcess child({ANGARIA_TEXT_POOL_WORKER, (_root / "test").string(), "unpublished"});
    child.expect('R');
    // The private worker staged bad bytes in the next free slots while holding
    // the actual writer lock. A killed writer releases it without publication.
    child.terminate();
    EXPECT_EQ(require_value(pools.usage()), (TextPoolUsage{0, 2, 0, 0, 24}));
    expect_error(pools.resolve_symbol({created._session.identity(), 1}), ErrorCode::NotFound);
    expect_error(pools.resolve_string({created._session.identity(), 1}), ErrorCode::NotFound);
    const auto symbol = require_value(pools.intern_symbol("valid"));
    const auto string = require_value(pools.intern_string("valid"));
    EXPECT_EQ(symbol._value, 1u);
    EXPECT_EQ(string._value, 1u);
    EXPECT_EQ(require_value(pools.resolve_symbol(symbol)), "valid");
    EXPECT_EQ(require_value(pools.resolve_string(string)), "valid");
  }
#endif
}
