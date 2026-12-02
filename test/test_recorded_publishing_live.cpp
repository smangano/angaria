// The child pauses on the production descriptor path. Only the test pipe
// coordinates the pause. The parent receives from the actual mapped resources.
#include "native_process.h"
#include "recorded_publishing_fixture.h"
#include "result_assertions.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <variant>

#ifndef ANGARIA_RECORDED_PUBLISHING_WORKER
#error ANGARIA_RECORDED_PUBLISHING_WORKER must name the Publishing process worker
#endif

namespace
{
  using namespace angaria;
  namespace recorded = angaria::detail::recorded;
  namespace support = angaria::test_support;
  using support::recorded_publishing_ring_stamp;
  using support::require_value;

  struct HintPause
  {
    const char* _mode;
    const char* _name;
    std::uint64_t _stamp;
  };

  class RecordedPublishingLive : public testing::TestWithParam<HintPause>
  {
  };

  void expect_receive(recorded::RecordedSource& source, const recorded::RecordedQueueOptions& options,
                      PublicationId publication, std::uint64_t sequence, std::uint64_t payload)
  {
    auto received = require_value(source.try_receive());
    ASSERT_TRUE(received);
    const auto* delivery = std::get_if<Delivery>(&*received);
    ASSERT_EQ(delivery != nullptr, options._acknowledged);
    const auto& message = delivery ? delivery->_message : std::get<MessageView>(*received);
    EXPECT_EQ(message._header._publication, publication);
    EXPECT_EQ(message._header._queue, options._queue);
    EXPECT_EQ(message._header._queueSequence, sequence);
    const auto bytes = support::recorded_queue_payload(support::recorded_queue_codec(options), payload);
    EXPECT_TRUE(std::ranges::equal(message._payload, bytes));
    if (delivery)
    {
      require_value(source.acknowledge(delivery->_token));
    }
  }
}

TEST_P(RecordedPublishingLive, PausedFanOutReturnsCreditAndWrapsIndependently)
{
  support::ProducerLogDirectory directory;
  const support::RecordedPublishingFixture fixture{
      directory.path(), AcceptancePolicy::AllDestinations, 1, DeliveryPolicy::AllowLoss};
  fixture.create();
  const auto& requiredQueue = fixture.queue(0);
  const auto& noneQueue = fixture.queue(1);
  const auto& lossQueue = fixture.queue(2);
  auto required = fixture.open_source(0);
  auto none = fixture.open_source(1);
  auto loss = fixture.open_source(2);

  support::NativeProcess original({ANGARIA_RECORDED_PUBLISHING_WORKER, directory.path().string(),
                                   "all-loss", "publish", GetParam()._mode});
  original.expect('O');
  const TaskClaim producer{requiredQueue._log._header._session, requiredQueue._log._header._producer,
                          original.receive<std::uint64_t>()};
  const PublicationId first{producer, original.receive<std::uint64_t>()};
  original.expect('R');
  EXPECT_EQ(recorded_publishing_ring_stamp(requiredQueue, 1), GetParam()._stamp);
  EXPECT_EQ(recorded_publishing_ring_stamp(noneQueue, 1), 0u);
  EXPECT_EQ(recorded_publishing_ring_stamp(lossQueue, 1), 0u);

  // Both consumers observe the one committed publication even though only
  // the first descriptor has been started. Receiving returns independent credit.
  expect_receive(required, requiredQueue, first, 1, support::recorded_publishing_test_value);
  EXPECT_EQ(support::recorded_queue_credit(requiredQueue), 1u);
  EXPECT_EQ(support::recorded_queue_credit(noneQueue), 0u);
  expect_receive(none, noneQueue, first, 1, support::recorded_publishing_test_value);
  EXPECT_EQ(support::recorded_queue_credit(noneQueue), 1u);

  // Complete independent messaging while the first producer still holds its
  // real writer lease and is unable to finish the Publishing call.
  const auto& independent = fixture.independent_queue();
  EXPECT_EQ(independent._log._header._session, producer._session);
  EXPECT_NE(independent._log._header._producer, producer._task);
  auto otherWriter = require_value(recorded::RecordedProducer::open(independent));
  auto otherReader = require_value(recorded::RecordedConsumer::open(independent));
  const auto otherId = require_value(otherWriter.next_publication_id());
  const auto otherBytes = support::recorded_queue_payload(support::recorded_queue_codec(independent), 83);
  const auto other = support::require_recorded_send(
      otherWriter.try_send(otherId, support::recorded_queue_message(independent, otherBytes)));
  EXPECT_EQ(other._queueSequence, 1u);
  const auto observed = require_value(otherReader.try_receive());
  ASSERT_TRUE(observed);
  EXPECT_EQ(observed->_header._publication, otherId);
  EXPECT_TRUE(std::ranges::equal(observed->_payload, otherBytes));

  original.proceed();
  original.expect('A');
  EXPECT_EQ(original.receive<std::uint64_t>(), static_cast<std::uint64_t>(PublicationStatus::Accepted));
  for (std::size_t route = 0; route != 3; ++route)
  {
    EXPECT_EQ(original.receive<std::uint64_t>(), 1u);
  }
  original.wait_success();
  EXPECT_EQ(recorded_publishing_ring_stamp(requiredQueue, 1), 1u);
  EXPECT_EQ(recorded_publishing_ring_stamp(noneQueue, 1), 0u); // Credit returned during the pause.

  auto writer = fixture.open_writer();
  EXPECT_GT(require_value(writer->claim())._incarnation, producer._incarnation);
  auto publisher = fixture.open_publisher(writer);
  const auto codec = support::recorded_queue_codec(requiredQueue);
  std::array<DestinationOutcome, 3> outcomes;
  PublicationId last{};
  for (std::uint64_t sequence = 2; sequence <= 4; ++sequence)
  {
    const auto bytes = support::recorded_queue_payload(codec, 100 + sequence);
    last = require_value(writer->next_publication_id());
    EXPECT_EQ(require_value(publisher.publish(last, support::recorded_queue_message(requiredQueue, bytes), outcomes)),
              PublicationStatus::Accepted);
    EXPECT_EQ(recorded_publishing_ring_stamp(requiredQueue, sequence), sequence);
    EXPECT_EQ(recorded_publishing_ring_stamp(noneQueue, sequence), sequence);
    EXPECT_EQ(recorded_publishing_ring_stamp(lossQueue, sequence), 0u);
    expect_receive(required, requiredQueue, last, sequence, 100 + sequence);
    expect_receive(none, noneQueue, last, sequence, 100 + sequence);
  }
  EXPECT_FALSE(require_value(required.try_receive()));
  EXPECT_FALSE(require_value(none.try_receive()));

  // The delayed loss-enabled Source reports exactly the skipped range, then
  // resolves the retained last publication through the log.
  const auto skipped = require_value(loss.try_receive());
  ASSERT_TRUE(skipped);
  const auto* gap = std::get_if<DeliveryGap>(&*skipped);
  ASSERT_NE(gap, nullptr);
  EXPECT_EQ(gap->_queue, lossQueue._queue);
  EXPECT_EQ(gap->_firstSequence, 1u);
  EXPECT_EQ(gap->_lastSequence, 3u);
  expect_receive(loss, lossQueue, last, 4, 104);
  EXPECT_FALSE(require_value(loss.try_receive()));
}

INSTANTIATE_TEST_SUITE_P(RealProcessPause, RecordedPublishingLive,
    testing::Values(HintPause{"before-stamp", "BeforeFirstStamp", 0}, HintPause{"first-hint", "AfterFirstStamp", 1}),
    [](const testing::TestParamInfo<HintPause>& info)
    {
      return std::string{info.param._name};
    });
