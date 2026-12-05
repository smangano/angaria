// Real-process qualification beneath public Task admission. A killed peer
// runs the production publisher and releases ownership without C++ cleanup.
// The private fixtures only establish a sealed topology and pause the worker.
#include "native_process.h"
#include "recorded_publishing_fixture.h"
#include "result_assertions.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <variant>

#ifndef ANGARIA_RECORDED_PUBLISHING_WORKER
#error ANGARIA_RECORDED_PUBLISHING_WORKER must name the independent Publishing worker
#endif

namespace
{
  using namespace angaria;
  namespace recorded = angaria::detail::recorded;
  namespace support = angaria::test_support;
  using support::expect_error;
  using support::recorded_publishing_ring_stamp;
  using support::recorded_publishing_routes;
  using support::recorded_publishing_test_value;
  using support::require_value;

  using Sequences = std::array<std::uint64_t, recorded_publishing_routes.size()>;
  using Outcomes = std::array<DestinationOutcome, recorded_publishing_routes.size()>;

  struct Stop
  {
    const char* _mode;
    const char* _name;
    bool _committed;
    bool _firstHintVisible;
  };

  constexpr std::array stops{
      Stop{"partial", "ProvisionalRecord", false, false},
      Stop{"before-commit", "CompleteBeforeTail", false, false},
      Stop{"after-commit", "AfterTail", true, false},
      Stop{"before-hint", "BeforeFirstHint", true, false},
      Stop{"before-stamp", "BeforeFirstStamp", true, false},
      Stop{"first-hint", "BetweenHints", true, true}};

  class InitialPublishingDeath : public testing::TestWithParam<std::tuple<Stop, AcceptancePolicy>>
  {
  };

  class RetryPublishingDeath : public testing::TestWithParam<Stop>
  {
  };

  std::string initial_stop_name(const testing::TestParamInfo<InitialPublishingDeath::ParamType>& info)
  {
    const auto& [stop, policy] = info.param;
    return std::string{policy == AcceptancePolicy::Partial ? "Partial" : "All"} + stop._name;
  }

  std::array<recorded::RecordedSource, recorded_publishing_routes.size()> open_sources(
      const support::RecordedPublishingFixture& fixture)
  {
    return {fixture.open_source(0), fixture.open_source(1), fixture.open_source(2)};
  }

  recorded::ProducerLogReader open_reader(const support::RecordedPublishingFixture& fixture)
  {
    const auto& route = fixture.queue(0);
    return require_value(recorded::ProducerLogReader::open(route._producerPaths._log, route._log));
  }

  void check_outcomes(const Outcomes& results, const Sequences& sequences)
  {
    for (std::size_t index = 0; index != results.size(); ++index)
    {
      const auto& result = results[index];
      EXPECT_EQ(result._queue, recorded_publishing_routes[index]);
      if (sequences[index] == 0)
      {
        EXPECT_EQ(result._status, DestinationStatus::Rejected);
        EXPECT_EQ(result._reason, ErrorCode::QueueFull);
        EXPECT_FALSE(result._queueSequence);
      }
      else
      {
        EXPECT_EQ(result._status, DestinationStatus::Accepted);
        EXPECT_EQ(result._reason, ErrorCode::None);
        EXPECT_EQ(result._queueSequence, sequences[index]);
      }
    }
  }

  void check_delivery(recorded::RecordedSource& source, const recorded::RecordedQueueOptions& route,
      PublicationId id, std::uint64_t sequence, std::uint64_t expectedValue,
      std::optional<UtcTimestamp> published = {}, std::optional<UtcTimestamp> enqueued = {})
  {
    const auto event = require_value(source.try_receive());
    ASSERT_TRUE(event);
    const auto* delivery = std::get_if<Delivery>(&*event);
    const auto* message = delivery ? &delivery->_message : std::get_if<MessageView>(&*event);
    ASSERT_NE(message, nullptr);
    EXPECT_EQ(delivery != nullptr, route._acknowledged);
    EXPECT_EQ(message->_header._publication, id);
    EXPECT_EQ(message->_header._schema, route._schema);
    EXPECT_EQ(message->_header._flags, 0xa55a33ccu);
    EXPECT_EQ(message->_header._queue, route._queue);
    EXPECT_EQ(message->_header._queueSequence, sequence);
    if (published)
    {
      EXPECT_EQ(message->_header._publishedAt, *published);
    }
    if (enqueued)
    {
      EXPECT_EQ(message->_header._enqueuedAt, *enqueued);
    }
    const auto codec = support::recorded_queue_codec(route);
    EXPECT_EQ(require_value(codec.decode(message->_payload)), std::vector<PayloadValue>{expectedValue});
    if (delivery)
    {
      require_value(source.acknowledge(delivery->_token));
    }
    EXPECT_EQ(support::recorded_queue_credit(route), sequence);
  }

  PublicationId direct_send(const recorded::RecordedQueueOptions& route,
      const std::shared_ptr<recorded::ProducerLog>& log, std::uint64_t payload, std::uint64_t sequence)
  {
    auto sender = require_value(recorded::RecordedProducer::open_shared(route, log));
    const auto codec = support::recorded_queue_codec(route);
    const auto bytes = support::recorded_queue_payload(codec, payload);
    const auto id = require_value(sender.next_publication_id());
    const auto accepted = support::require_recorded_send(sender.try_send(id, support::recorded_queue_message(route, bytes)));
    EXPECT_EQ(accepted._queueSequence, sequence);
    return id;
  }

  void check_recovering_owner(const std::filesystem::path& directory, const support::RecordedPublishingFixture& fixture,
      recorded::ProducerLogReader& reader, std::uint64_t expectedTail)
  {
    support::NativeProcess recovery({ANGARIA_RECORDED_PUBLISHING_WORKER, directory.string(), "partial", "recover", "before-scan"});
    // The recovering process has acquired the actual producer claim but has
    // not rebuilt its local index. Readers still recognize the same cut.
    recovery.expect('R');
    const auto& options = fixture.queue(0);
    expect_error(recorded::ProducerLog::open_writer(options._producerPaths, options._log), ErrorCode::OwnershipBusy);
    EXPECT_EQ(require_value(reader.committed_end()), expectedTail);
    recovery.terminate();
  }
} // namespace

TEST_P(InitialPublishingDeath, RealStopPreservesAtomicAcceptanceAndQueueProgress)
{
  const auto [stop, policy] = GetParam();
  const bool partial = policy == AcceptancePolicy::Partial;
  support::ProducerLogDirectory directory;
  const support::RecordedPublishingFixture fixture(directory.path(), policy);
  fixture.create();
  auto sources = open_sources(fixture);

  const auto& route = fixture.queue(0);
  const auto codec = support::recorded_queue_codec(route);
  const auto bytes = support::recorded_queue_payload(codec, recorded_publishing_test_value);
  const auto message = support::recorded_queue_message(route, bytes);
  const Sequences earlier{0, partial ? 1u : 0u, 0};
  std::optional<PublicationId> blocker;
  if (partial)
  {
    // Fill the second Queue using its only credit. The child must keep this
    // rejection in the same ordered snapshot as the other two acceptances.
    blocker = direct_send(fixture.queue(1), fixture.open_writer(), 11, earlier[1]);
  }
  auto reader = open_reader(fixture);
  auto frozen = require_value(reader.capture());

  support::NativeProcess worker({ANGARIA_RECORDED_PUBLISHING_WORKER, directory.path().string(),
                                partial ? "partial" : "all", "publish", stop._mode});
  worker.expect('O');
  const auto claim = TaskClaim{route._log._header._session, route._log._header._producer, worker.receive<std::uint64_t>()};
  const auto publication = PublicationId{claim, worker.receive<std::uint64_t>()};
  worker.expect('R');
  expect_error(recorded::ProducerLog::open_writer(route._producerPaths, route._log), ErrorCode::OwnershipBusy);

  auto paused = require_value(reader.capture());
  EXPECT_EQ(paused.record_count(), frozen.record_count() + (stop._committed ? 1u : 0u));
  if (blocker)
  {
    ASSERT_TRUE(require_value(reader.next(paused)));
    ASSERT_TRUE(require_value(reader.next(frozen)));
  }
  EXPECT_FALSE(require_value(reader.next(frozen)));
  const auto record = require_value(reader.next(paused));
  ASSERT_EQ(bool(record), stop._committed);
  EXPECT_FALSE(require_value(reader.next(paused)));

  Sequences accepted{};
  if (record)
  {
    EXPECT_EQ(record->_header._publication, publication);
    EXPECT_EQ(record->_publishingSet, support::recorded_publishing_set);
    EXPECT_EQ(record->_acceptance, policy);
    ASSERT_EQ(record->destination_count(), recorded_publishing_routes.size());
    EXPECT_EQ(require_value(codec.decode(record->_payload)), std::vector<PayloadValue>{recorded_publishing_test_value});
    for (std::size_t index = 0; index != accepted.size(); ++index)
    {
      const auto row = require_value(record->destination_at(index));
      const bool rejected = partial && index == 1;
      EXPECT_EQ(row._queue, recorded_publishing_routes[index]);
      EXPECT_EQ(row._status, rejected ? DestinationStatus::Rejected : DestinationStatus::Accepted);
      EXPECT_EQ(row._reason, rejected ? ErrorCode::QueueFull : ErrorCode::None);
      accepted[index] = rejected ? 0 : 1;
      EXPECT_EQ(row._queueSequence, accepted[index]);
    }
  }
  for (std::size_t index = 0; index != sources.size(); ++index)
  {
    const auto& input = fixture.queue(index);
    const auto expectedStamp = index == 0 && stop._firstHintVisible ? 1u : earlier[index];
    EXPECT_EQ(recorded_publishing_ring_stamp(input, 1), expectedStamp);
    if (earlier[index] != 0)
    {
      check_delivery(sources[index], input, *blocker, earlier[index], 11);
    }
    if (accepted[index] != 0)
    {
      const auto row = require_value(record->destination_at(index));
      // Even routes whose descriptors were never stamped catch up from the
      // same committed log tail without waiting for the publisher to resume.
      check_delivery(sources[index], input, publication, accepted[index], recorded_publishing_test_value,
                     record->_header._publishedAt, row._enqueuedAt);
    }
    EXPECT_FALSE(require_value(sources[index].try_receive()));
  }
  worker.terminate();

  const auto replacement = fixture.open_writer();
  EXPECT_GT(require_value(replacement->claim())._incarnation, claim._incarnation);
  auto publisher = fixture.open_publisher(replacement);
  EXPECT_EQ(bool(require_value(replacement->lookup(publication))), stop._committed);
  Outcomes results;
  if (stop._committed)
  {
    EXPECT_EQ(require_value(publisher.publish(publication, message, results)),
              partial ? PublicationStatus::Partial : PublicationStatus::Accepted);
    check_outcomes(results, accepted);
  }
  else
  {
    expect_error(publisher.publish(publication, message, results), ErrorCode::InvalidArgument);
  }
  EXPECT_EQ(require_value(replacement->committed_end()), paused.committed_end());

  // A subsequent all-eligible append either overwrites the ignored suffix or
  // follows the committed record. Each Queue resumes its own sequence.
  const auto next = require_value(replacement->next_publication_id());
  EXPECT_EQ(require_value(publisher.publish(next, message, results)), PublicationStatus::Accepted);
  Sequences continued{};
  for (std::size_t index = 0; index != sources.size(); ++index)
  {
    continued[index] = earlier[index] + accepted[index] + 1;
    check_delivery(sources[index], fixture.queue(index), next, continued[index], recorded_publishing_test_value);
    EXPECT_FALSE(require_value(sources[index].try_receive()));
  }
  check_outcomes(results, continued);
}

TEST(RecordedOpaquePublishingDeath, ReplacementPreservesExactPayloadOnlyAfterTheTailCommit)
{
  for (const auto& stop : {stops[1], stops[2]})
  {
    SCOPED_TRACE(stop._name);
    support::ProducerLogDirectory directory;
    const support::RecordedPublishingFixture fixture(directory.path(), AcceptancePolicy::AllDestinations, 1,
        DeliveryPolicy::RecoverFromLog, PayloadProfile::BoundedBytes);
    fixture.create();
    auto sources = open_sources(fixture);
    auto reader = open_reader(fixture);
    auto frozen = require_value(reader.capture());
    const auto& route = fixture.queue(0);

    support::NativeProcess worker({ANGARIA_RECORDED_PUBLISHING_WORKER, directory.path().string(),
                                  "all-opaque", "publish", stop._mode});
    worker.expect('O');
    const auto claim = TaskClaim{route._log._header._session, route._log._header._producer, worker.receive<std::uint64_t>()};
    const auto id = PublicationId{claim, worker.receive<std::uint64_t>()};
    worker.expect('R');
    worker.terminate();

    auto cut = require_value(reader.capture());
    EXPECT_FALSE(require_value(reader.next(frozen)));
    const auto original = require_value(reader.next(cut));
    ASSERT_EQ(bool(original), stop._committed);
    EXPECT_FALSE(require_value(reader.next(cut)));
    if (original)
    {
      EXPECT_EQ(original->_header._publication, id);
      EXPECT_EQ(original->_header._format, PayloadFormat::OpaqueBytes);
      EXPECT_EQ(original->_header._payloadBytes, support::recorded_publishing_opaque_bytes.size());
      EXPECT_TRUE(std::ranges::equal(original->_payload, support::recorded_publishing_opaque_bytes));
    }

    const auto replacement = fixture.open_writer();
    EXPECT_GT(require_value(replacement->claim())._incarnation, claim._incarnation);
    EXPECT_EQ(bool(require_value(replacement->lookup(id))), stop._committed);
    auto publisher = fixture.open_publisher(replacement);
    const auto message = support::recorded_publishing_opaque_message(route);
    Outcomes outcomes;
    if (stop._committed)
    {
      EXPECT_EQ(require_value(publisher.publish(id, message, outcomes)), PublicationStatus::Accepted);
      check_outcomes(outcomes, {1, 1, 1});
    }
    else
    {
      expect_error(publisher.publish(id, message, outcomes), ErrorCode::InvalidArgument);
    }
    EXPECT_EQ(require_value(replacement->committed_end()), cut.committed_end());

    for (std::size_t index = 0; index != sources.size(); ++index)
    {
      // Neither fault boundary installed a descriptor. The acquired log tail
      // alone determines whether the exact payload reaches each Source.
      EXPECT_EQ(recorded_publishing_ring_stamp(fixture.queue(index), 1), 0u);
      const auto event = require_value(sources[index].try_receive());
      ASSERT_EQ(bool(event), stop._committed);
      if (event)
      {
        const auto* delivery = std::get_if<Delivery>(&*event);
        const auto* view = delivery ? &delivery->_message : std::get_if<MessageView>(&*event);
        ASSERT_NE(view, nullptr);
        EXPECT_EQ(delivery != nullptr, fixture.queue(index)._acknowledged);
        EXPECT_EQ(view->_header._publication, id);
        EXPECT_EQ(view->_header._format, PayloadFormat::OpaqueBytes);
        EXPECT_EQ(view->_header._payloadBytes, support::recorded_publishing_opaque_bytes.size());
        EXPECT_TRUE(std::ranges::equal(view->_payload, support::recorded_publishing_opaque_bytes));
        if (delivery)
        {
          require_value(sources[index].acknowledge(delivery->_token));
        }
      }
    }

    const auto next = require_value(replacement->next_publication_id());
    EXPECT_EQ(require_value(publisher.publish(next, message, outcomes)), PublicationStatus::Accepted);
    const std::uint64_t sequence = stop._committed ? 2 : 1;
    check_outcomes(outcomes, {sequence, sequence, sequence});
  }
}

TEST_P(RetryPublishingDeath, ReplacementResolvesOlderRetryAndDoesNotSpendCreditTwice)
{
  const auto stop = GetParam();
  support::ProducerLogDirectory directory;
  const support::RecordedPublishingFixture fixture(directory.path());
  fixture.create();
  auto sources = open_sources(fixture);
  const auto& first = fixture.queue(0);
  const auto codec = support::recorded_queue_codec(first);
  const auto bytes = support::recorded_queue_payload(codec, recorded_publishing_test_value);
  const auto message = support::recorded_queue_message(first, bytes);
  PublicationId original;
  UtcTimestamp published;
  std::uint64_t originalOffset{};
  Outcomes results;
  {
    const auto log = fixture.open_writer();
    auto publisher = fixture.open_publisher(log);
    // Both rejected destinations have genuine backpressure. Keep the first
    // route free and append a newer ID before the original becomes retryable.
    const auto blocker1 = direct_send(fixture.queue(1), log, 11, 1);
    const auto blocker2 = direct_send(fixture.queue(2), log, 12, 1);
    original = require_value(log->next_publication_id());
    ASSERT_EQ(require_value(publisher.publish(original, message, results)), PublicationStatus::Partial);
    check_outcomes(results, {1, 0, 0});
    const auto reference = require_value(log->lookup(original));
    ASSERT_TRUE(reference);
    originalOffset = reference->_offset;
    published = require_value(log->view(*reference))._header._publishedAt;
    check_delivery(sources[0], first, original, 1, recorded_publishing_test_value, published);
    const auto newer = direct_send(first, log, 84, 2);
    EXPECT_GT(newer._sequence, original._sequence);
    check_delivery(sources[0], first, newer, 2, 84);
    check_delivery(sources[1], fixture.queue(1), blocker1, 1, 11);
    check_delivery(sources[2], fixture.queue(2), blocker2, 1, 12);
  }

  auto reader = open_reader(fixture);
  auto frozen = require_value(reader.capture());
  ASSERT_EQ(frozen.record_count(), 4u);
  support::NativeProcess worker({ANGARIA_RECORDED_PUBLISHING_WORKER, directory.path().string(), "partial", "retry", stop._mode,
      std::to_string(original._producer._incarnation), std::to_string(original._sequence)});
  worker.expect('O');
  const auto retryIncarnation = worker.receive<std::uint64_t>();
  EXPECT_GT(retryIncarnation, original._producer._incarnation);
  EXPECT_EQ(worker.receive<std::uint64_t>(), original._sequence);
  worker.expect('R');

  auto paused = require_value(reader.capture());
  EXPECT_EQ(paused.record_count(), 4u + (stop._committed ? 1u : 0u));
  for (std::size_t index = 0; index != frozen.record_count(); ++index)
  {
    ASSERT_TRUE(require_value(reader.next(frozen)));
    ASSERT_TRUE(require_value(reader.next(paused)));
  }
  EXPECT_FALSE(require_value(reader.next(frozen)));
  const auto retry = require_value(reader.next(paused));
  ASSERT_EQ(bool(retry), stop._committed);
  EXPECT_FALSE(require_value(reader.next(paused)));
  EXPECT_EQ(recorded_publishing_ring_stamp(first, 2), 2u);
  EXPECT_EQ(recorded_publishing_ring_stamp(fixture.queue(1), 2), stop._firstHintVisible ? 2u : 1u);
  EXPECT_EQ(recorded_publishing_ring_stamp(fixture.queue(2), 2), 1u);
  EXPECT_FALSE(require_value(sources[0].try_receive()));
  if (retry)
  {
    EXPECT_EQ(retry->_header._publication, original);
    EXPECT_EQ(retry->_header._publishedAt, published);
    EXPECT_EQ(retry->_originalOffset, originalOffset);
    EXPECT_EQ(retry->_retryIncarnation, retryIncarnation);
    ASSERT_EQ(retry->destination_count(), 2u);
    EXPECT_EQ(require_value(codec.decode(retry->_payload)), std::vector<PayloadValue>{recorded_publishing_test_value});
    for (std::size_t index = 1; index != sources.size(); ++index)
    {
      const auto row = require_value(retry->destination_at(index - 1));
      EXPECT_EQ(row._queue, recorded_publishing_routes[index]);
      EXPECT_EQ(row._queueSequence, 2u);
      check_delivery(sources[index], fixture.queue(index), original, 2, recorded_publishing_test_value, published, row._enqueuedAt);
    }
  }
  EXPECT_FALSE(require_value(sources[1].try_receive()));
  EXPECT_FALSE(require_value(sources[2].try_receive()));
  worker.terminate();

  if (stop._firstHintVisible)
  {
    check_recovering_owner(directory.path(), fixture, reader, paused.committed_end());
    check_recovering_owner(directory.path(), fixture, reader, paused.committed_end());
  }
  const auto replacement = fixture.open_writer();
  EXPECT_GT(require_value(replacement->claim())._incarnation, retryIncarnation);
  auto publisher = fixture.open_publisher(replacement);
  const auto before = require_value(replacement->lookup(original));
  ASSERT_TRUE(before);
  EXPECT_EQ(before->_offset, originalOffset);
  const auto status = require_value(replacement->publication_outcomes(require_value(replacement->view(*before)), results));
  EXPECT_EQ(status, stop._committed ? PublicationStatus::Accepted : PublicationStatus::Partial);
  check_outcomes(results, stop._committed ? Sequences{1, 2, 2} : Sequences{1, 0, 0});

  // A stopped precommit retry can be completed by the new owner. A committed
  // retry instead returns its existing routes, with zero additional records.
  const std::array subset{recorded_publishing_routes[2], recorded_publishing_routes[1]};
  EXPECT_EQ(require_value(publisher.retry(original, subset, results)), PublicationStatus::Accepted);
  check_outcomes(results, {1, 2, 2});
  EXPECT_EQ(require_value(replacement->record_count()), 5u);
  if (stop._committed)
  {
    EXPECT_EQ(require_value(replacement->committed_end()), paused.committed_end());
  }
  else
  {
    check_delivery(sources[1], fixture.queue(1), original, 2, recorded_publishing_test_value, published);
    check_delivery(sources[2], fixture.queue(2), original, 2, recorded_publishing_test_value, published);
  }
  EXPECT_EQ(require_value(publisher.publish(original, message, results)), PublicationStatus::Accepted);
  check_outcomes(results, {1, 2, 2});
  EXPECT_EQ(require_value(replacement->record_count()), 5u);

  // Both retry destinations spent exactly one sequence despite interruption,
  // redelivery of the report, and reuse of their one-slot rings.
  const auto next = require_value(replacement->next_publication_id());
  EXPECT_EQ(require_value(publisher.publish(next, message, results)), PublicationStatus::Accepted);
  check_outcomes(results, {3, 3, 3});
  for (std::size_t index = 0; index != sources.size(); ++index)
  {
    check_delivery(sources[index], fixture.queue(index), next, 3, recorded_publishing_test_value);
    EXPECT_FALSE(require_value(sources[index].try_receive()));
  }
}

INSTANTIATE_TEST_SUITE_P(RealProcessStops, InitialPublishingDeath,
    testing::Combine(testing::ValuesIn(stops), testing::Values(AcceptancePolicy::AllDestinations, AcceptancePolicy::Partial)),
    initial_stop_name);

INSTANTIATE_TEST_SUITE_P(RealProcessStops, RetryPublishingDeath, testing::ValuesIn(stops),
    [](const testing::TestParamInfo<RetryPublishingDeath::ParamType>& info)
    {
      return std::string{info.param._name};
    });
