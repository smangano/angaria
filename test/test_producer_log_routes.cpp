// Private routing-cost qualification. Prepared opaque producer records avoid
// application schema setup; all cursor, inode, commitment and decoder checks
// are the production ones. A route is metadata, never a message-delivery view.
#include "producer_log_fixture.h"
#include "native_file.h"
#include "performance_diagnostics.h"
#include "result_assertions.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <type_traits>

namespace
{
  using namespace angaria;
  namespace recorded = angaria::detail::recorded;
  namespace mapped = angaria::detail::mapped;
  namespace diagnostics = angaria::detail::diagnostics;
  namespace support = angaria::test_support;
  using support::expect_error;
  using support::require_value;

  static_assert(std::is_trivially_copyable_v<recorded::ProducerRoute>);
  constexpr std::array route_payload{std::byte{0x11}, std::byte{0x22}, std::byte{0x33}, std::byte{0x44}};

  class ProducerRouteTest : public testing::Test
  {
  protected:
    void SetUp() override
    {
      require_value(recorded::ProducerLog::create(_paths, _options));
    }

    recorded::ProducerLog writer() const
    {
      return require_value(recorded::ProducerLog::open_writer(_paths, _options));
    }

    recorded::ProducerLogReader reader() const
    {
      return require_value(recorded::ProducerLogReader::open(_paths._log, _options));
    }

    static recorded::ProducerAppendResult append(recorded::ProducerLog& producer, QueueId queue = QueueId{4})
    {
      return require_value(producer.append(support::producer_append_request(
          require_value(producer.next_publication_id()), route_payload, queue)));
    }

    static void expect_work(const diagnostics::Sample& work, std::uint64_t routes, std::uint64_t decodes)
    {
      if constexpr (diagnostics::instrumentation_enabled)
      {
        EXPECT_TRUE(work._valid);
        EXPECT_EQ(work._counters[static_cast<std::size_t>(diagnostics::Counter::ProducerRouteProbes)], routes);
        EXPECT_EQ(work._counters[static_cast<std::size_t>(diagnostics::Counter::ProducerRecordDecodes)], decodes);
        for (const auto counter : {diagnostics::Counter::ProducerTailAcquisitions,
            diagnostics::Counter::NativeReadCalls, diagnostics::Counter::NativeMapCalls,
            diagnostics::Counter::NativeUnmapCalls, diagnostics::Counter::FileStatCalls})
        {
          EXPECT_EQ(work._counters[static_cast<std::size_t>(counter)], 0u);
        }
      }
    }

    support::ProducerLogDirectory _directory;
    recorded::ProducerLogPaths _paths{support::producer_log_paths(_directory.path())};
    recorded::ProducerLogOptions _options{support::producer_log_options(1048576, 128)};
  };

  TEST_F(ProducerRouteTest, OneProbeFullyValidatesOnlyOneNewRecordOfABoundedSuffix)
  {
    auto producer = writer();
    auto replay = reader();
    auto cursor = require_value(replay.capture());
    const auto first = append(producer);
    for (std::uint64_t index = 1; index < 96; ++index)
    {
      (void)append(producer, index % 2 == 0 ? QueueId{4} : QueueId{5});
    }
    const auto cut = require_value(replay.committed_end());
    diagnostics::Sample work;
    std::optional<recorded::ProducerRoute> route;
    {
      diagnostics::Capture capture(work, diagnostics::Collection::Counts);
      route = require_value(replay.poll_route(cursor, cut));
    }
    ASSERT_TRUE(route);
    EXPECT_EQ(*route, (recorded::ProducerRoute{first._reference, QueueId{4}, 1}));
    EXPECT_EQ(cursor.record_count(), 1u);
    EXPECT_EQ(cursor.committed_end(), first._reference._end);
    EXPECT_EQ(require_value(replay.queue_sequence(QueueId{4})), 1u);
    EXPECT_EQ(require_value(replay.queue_sequence(QueueId{5})), 0u);
    expect_work(work, 1, 1);
  }

  TEST_F(ProducerRouteTest, CachedForeignDirectRecordsAdvanceOneStepWithoutDecoding)
  {
    auto producer = writer();
    auto replay = reader();
    auto indexing = require_value(replay.capture());
    auto cached = indexing;
    auto filtered = indexing;
    const auto foreign = append(producer, QueueId{5});
    const auto selected = append(producer, QueueId{4});
    const auto cut = require_value(replay.committed_end());

    // The first reader cursor still validates a new foreign record in full.
    bool skipped{};
    diagnostics::Sample freshWork;
    {
      diagnostics::Capture capture(freshWork, diagnostics::Collection::Counts);
      const auto record = require_value(replay.poll_queue(indexing, cut, QueueId{4}, skipped));
      ASSERT_TRUE(record);
      EXPECT_EQ(record->_reference, foreign._reference);
      EXPECT_FALSE(skipped);
    }
    expect_work(freshWork, 0, 1);
    ASSERT_TRUE(require_value(replay.poll_next(indexing, cut)));

    // An independent cursor through the same cut would otherwise decode both.
    diagnostics::Sample baselineWork;
    {
      diagnostics::Capture capture(baselineWork, diagnostics::Collection::Counts);
      ASSERT_TRUE(require_value(replay.poll_next(cached, cut)));
      ASSERT_TRUE(require_value(replay.poll_next(cached, cut)));
    }
    expect_work(baselineWork, 0, 2);

    diagnostics::Sample filteredWork;
    {
      diagnostics::Capture capture(filteredWork, diagnostics::Collection::Counts);
      EXPECT_FALSE(require_value(replay.poll_queue(filtered, cut, QueueId{4}, skipped)));
      EXPECT_TRUE(skipped);
      EXPECT_EQ(filtered.committed_end(), foreign._reference._end);
      const auto record = require_value(replay.poll_queue(filtered, cut, QueueId{4}, skipped));
      ASSERT_TRUE(record);
      EXPECT_FALSE(skipped);
      EXPECT_EQ(record->_reference, selected._reference);
      EXPECT_FALSE(require_value(replay.poll_queue(filtered, cut, QueueId{4}, skipped)));
      EXPECT_FALSE(skipped);
    }
    expect_work(filteredWork, 2, 1);
    EXPECT_EQ(filtered.committed_end(), cut);
  }

  TEST_F(ProducerRouteTest, PrivatePublishingProjectsEitherQueueWithoutDecodingCachedRecordsAgain)
  {
    auto options = _options;
    options._queues.push_back(QueueId{6});
    constexpr PublishingQueueSetId set{9};
    const std::array destinations{QueueId{5}, QueueId{4}};
    support::enable_producer_publishing(options, set, destinations);
    const auto paths = support::producer_log_paths(_directory.path(), "publishing");
    require_value(recorded::ProducerLog::create(paths, options));
    auto producer = require_value(recorded::ProducerLog::open_writer(paths, options));
    auto replay = require_value(recorded::ProducerLogReader::open(paths._log, options));
    auto queueFive = require_value(replay.capture());
    auto queueFour = queueFive;
    auto queueSix = queueFive;
    const auto direct = append(producer, QueueId{4});
    const auto published = require_value(producer.append(support::producer_publishing_append_request(
        require_value(producer.next_publication_id()), route_payload, set, destinations)));
    const auto cut = require_value(replay.committed_end());

    // Each probe accounts for one committed record, even when that record
    // did not accept the requested Queue. Only reaching the cut is empty.
    diagnostics::Sample firstWork;
    std::optional<recorded::ProducerRoute> skipped;
    std::optional<recorded::ProducerRoute> routeFive;
    {
      diagnostics::Capture capture(firstWork, diagnostics::Collection::Counts);
      skipped = require_value(replay.poll_route(queueFive, cut, QueueId{5}));
      routeFive = require_value(replay.poll_route(queueFive, cut, QueueId{5}));
    }
    ASSERT_TRUE(skipped && routeFive);
    EXPECT_EQ(*skipped, (recorded::ProducerRoute{direct._reference, QueueId::Invalid, 0}));
    EXPECT_EQ(*routeFive, (recorded::ProducerRoute{published._reference, QueueId{5}, 1}));
    EXPECT_FALSE(require_value(replay.poll_route(queueFive, cut, QueueId{5})));
    expect_work(firstWork, 2, 2);

    // Another Queue can discover a different sequence on that same record
    // without revalidating the record or changing the earlier cursor.
    diagnostics::Sample cachedWork;
    std::optional<recorded::ProducerRoute> directFour;
    std::optional<recorded::ProducerRoute> routeFour;
    std::optional<recorded::ProducerRoute> missingSix;
    {
      diagnostics::Capture capture(cachedWork, diagnostics::Collection::Counts);
      directFour = require_value(replay.poll_route(queueFour, cut, QueueId{4}));
      routeFour = require_value(replay.poll_route(queueFour, cut, QueueId{4}));
      (void)require_value(replay.poll_route(queueSix, cut, QueueId{6}));
      missingSix = require_value(replay.poll_route(queueSix, cut, QueueId{6}));
    }
    ASSERT_TRUE(directFour && routeFour && missingSix);
    EXPECT_EQ(*directFour, (recorded::ProducerRoute{direct._reference, QueueId{4}, 1}));
    EXPECT_EQ(*routeFour, (recorded::ProducerRoute{published._reference, QueueId{4}, 2}));
    EXPECT_EQ(*missingSix, (recorded::ProducerRoute{published._reference, QueueId::Invalid, 0}));
    expect_work(cachedWork, 4, 0);
    EXPECT_EQ(require_value(replay.queue_sequence(QueueId{6})), 0u);
  }

  TEST_F(ProducerRouteTest, CachedRoutingAvoidsRecordDecodesAndSelectedViewStillDecodes)
  {
    auto producer = writer();
    auto replay = reader();
    auto initial = require_value(replay.capture());
    const auto first = append(producer);
    const auto second = append(producer, QueueId{5});
    const auto third = append(producer);
    // A shared reader validates each immutable record once, even if another
    // input then traverses the same retained history to discover its route.
    const auto validated = require_value(replay.capture());
    const auto cut = validated.committed_end();
    diagnostics::Sample routing;
    std::array<std::optional<recorded::ProducerRoute>, 3> routes;
    bool empty{};
    {
      diagnostics::Capture capture(routing, diagnostics::Collection::Counts);
      for (auto& route : routes)
      {
        route = require_value(replay.poll_route(initial, cut));
      }
      empty = !require_value(replay.poll_route(initial, cut));
    }
    ASSERT_TRUE(routes[0] && routes[1] && routes[2]);
    EXPECT_EQ(*routes[0], (recorded::ProducerRoute{first._reference, QueueId{4}, 1}));
    EXPECT_EQ(*routes[1], (recorded::ProducerRoute{second._reference, QueueId{5}, 1}));
    EXPECT_EQ(*routes[2], (recorded::ProducerRoute{third._reference, QueueId{4}, 2}));
    EXPECT_TRUE(empty);
    expect_work(routing, 3, 0);

    diagnostics::Sample selected;
    {
      diagnostics::Capture capture(selected, diagnostics::Collection::Counts);
      const auto message = require_value(replay.view(routes[2]->_reference));
      EXPECT_EQ(require_value(message.destination_at(0))._queue, routes[2]->_queue);
      EXPECT_EQ(require_value(message.destination_at(0))._queueSequence, routes[2]->_queueSequence);
      EXPECT_TRUE(std::equal(route_payload.begin(), route_payload.end(), message._payload.begin(), message._payload.end()));
    }
    // This positive control prevents a zero-decode result from merely proving
    // diagnostics were absent: obtaining the selected message still validates.
    expect_work(selected, 0, 1);
  }

  TEST_F(ProducerRouteTest, RouteAndMessageCursorsInterleaveWithoutSharingTheirPositions)
  {
    auto producer = writer();
    auto replay = reader();
    auto routes = require_value(replay.capture());
    auto messages = routes;
    const auto first = append(producer);
    const auto second = append(producer, QueueId{5});
    const auto cut = require_value(replay.committed_end());
    EXPECT_EQ(require_value(replay.poll_route(routes, cut))->_reference, first._reference);
    EXPECT_EQ(require_value(replay.poll_next(messages, cut))->_reference, first._reference);
    EXPECT_EQ(require_value(replay.poll_next(messages, cut))->_reference, second._reference);
    const auto next = require_value(replay.poll_route(routes, cut));
    ASSERT_TRUE(next);
    EXPECT_EQ(next->_reference, second._reference);
    EXPECT_EQ(next->_queue, QueueId{5});
    EXPECT_FALSE(require_value(replay.poll_route(routes, cut)));
    EXPECT_FALSE(require_value(replay.poll_next(messages, cut)));
  }

  TEST_F(ProducerRouteTest, FiniteRouteCutExcludesLaterRecordsEvenWhenTheSharedIndexHasThem)
  {
    auto producer = writer();
    auto replay = reader();
    auto cursor = require_value(replay.capture());
    const auto first = append(producer);
    const auto second = append(producer, QueueId{5});
    const auto finite = require_value(replay.committed_end());
    EXPECT_EQ(require_value(replay.poll_route(cursor, finite))->_reference, first._reference);
    const auto later = append(producer);
    EXPECT_EQ(require_value(replay.capture()).record_count(), 3u);
    EXPECT_EQ(require_value(replay.poll_route(cursor, finite))->_reference, second._reference);
    EXPECT_FALSE(require_value(replay.poll_route(cursor, finite)));
    EXPECT_EQ(cursor.record_count(), 2u);
    EXPECT_EQ(cursor.committed_end(), finite);
    EXPECT_EQ(require_value(replay.poll_route(cursor, later._reference._end))->_reference, later._reference);
  }

  TEST_F(ProducerRouteTest, AnEmptyFiniteRouteCutStaysEmptyAfterAnotherCursorRefreshes)
  {
    auto producer = writer();
    auto replay = reader();
    auto cursor = require_value(replay.capture());
    const auto emptyCut = require_value(replay.committed_end());
    const auto accepted = append(producer);
    EXPECT_EQ(require_value(replay.capture()).record_count(), 1u);
    EXPECT_FALSE(require_value(replay.poll_route(cursor, emptyCut)));
    EXPECT_EQ(cursor.record_count(), 0u);
    EXPECT_EQ(require_value(replay.poll_route(cursor, accepted._reference._end))->_reference, accepted._reference);
  }

  TEST_F(ProducerRouteTest, ForeignAndUnacquiredCutsRejectBeforeAdvancingAnOtherwiseValidCursor)
  {
    auto producer = writer();
    auto replay = reader();
    auto cursor = require_value(replay.capture());
    const auto accepted = append(producer);
    // Knowing a writer's integer tail is not a substitute for this reader's
    // own acquired commitment boundary.
    expect_error(replay.poll_route(cursor, accepted._reference._end), ErrorCode::InvalidArgument);
    EXPECT_EQ(cursor.record_count(), 0u);
    const auto cut = require_value(replay.committed_end());
    for (const auto forged : {cut + 8, cut - 1, _options._header._fileBytes + 8})
    {
      expect_error(replay.poll_route(cursor, forged), ErrorCode::InvalidArgument);
      EXPECT_EQ(cursor.record_count(), 0u);
      EXPECT_EQ(cursor.committed_end(), recorded::producer_header_bytes);
    }
    const auto otherPaths = support::producer_log_paths(_directory.path(), "other");
    require_value(recorded::ProducerLog::create(otherPaths, _options));
    auto other = require_value(recorded::ProducerLogReader::open(otherPaths._log, _options));
    auto foreign = require_value(other.capture());
    expect_error(replay.poll_route(foreign, cut), ErrorCode::InvalidArgument);
    EXPECT_EQ(foreign.record_count(), 0u);
    EXPECT_EQ(require_value(replay.poll_route(cursor, cut))->_reference, accepted._reference);
  }

  TEST_F(ProducerRouteTest, AnAlignedCutInsideAnAcceptedRecordCannotAdvanceTheCursor)
  {
    auto producer = writer();
    const auto accepted = append(producer);
    auto replay = reader();
    auto cursor = require_value(replay.capture());
    expect_error(replay.poll_route(cursor, accepted._reference._offset + 8), ErrorCode::IoError);
    // The full record was already indexed. Rejecting the caller's malformed
    // bound leaves that validated state usable and its cursor still at record 1.
    EXPECT_EQ(require_value(replay.poll_route(cursor, accepted._reference._end))->_reference, accepted._reference);
  }

  TEST_F(ProducerRouteTest, NewlyCommittedCorruptionCannotBecomeARouteAndFencesTheReader)
  {
    auto producer = writer();
    auto replay = reader();
    auto cursor = require_value(replay.capture());
    auto oldCursor = cursor;
    const auto first = append(producer);
    const auto firstCut = require_value(replay.committed_end());
    ASSERT_TRUE(require_value(replay.poll_route(cursor, firstCut)));
    const auto damaged = append(producer, QueueId{5});
    producer = recorded::ProducerLog{};
    const auto cut = require_value(replay.committed_end());
    auto file = require_value(mapped::NativeFile::open_existing(_paths._log, mapped::FileAccess::ReadWrite));
    const std::array bad{std::byte{1}};
    // Serialized private corruption of a NEW record, before this reader has
    // indexed it. Cached committed records are immutable in supported usage.
    require_value(file.write_exact(damaged._reference._offset + 114, bad));
    expect_error(replay.poll_route(cursor, cut), ErrorCode::IoError);
    EXPECT_EQ(cursor.record_count(), 1u);
    EXPECT_EQ(cursor.committed_end(), first._reference._end);
    const std::array original{std::byte{0}};
    require_value(file.write_exact(damaged._reference._offset + 114, original));
    expect_error(replay.poll_route(cursor, cut), ErrorCode::IoError);
    expect_error(replay.poll_route(oldCursor, firstCut), ErrorCode::IoError);
    expect_error(replay.view(first._reference), ErrorCode::IoError);
    auto reopened = reader();
    auto repaired = require_value(reopened.capture());
    EXPECT_EQ(require_value(reopened.poll_route(repaired, cut))->_reference, first._reference);
    EXPECT_EQ(require_value(reopened.poll_route(repaired, cut))->_reference, damaged._reference);
  }
}
