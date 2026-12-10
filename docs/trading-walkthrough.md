# Run the five-process release walkthrough

The walkthrough starts MarketData, Strategy, Risk, Exchange and Audit as five independent processes. A short-lived Setup process creates the Session first. MarketData also owns a separate Task called MarketTelemetry for the ephemeral feed. The original trading lesson introduces the recorded order, decision and execution relationships. [Trading primer](primer.md#22-run-a-five-process-trading-simulation) · [Release configuration](../examples/primer/trading-release.toml)

## Start a fresh Session

Build the role executable, native configuration validator, and operator inspector. Run the coordinator with a fresh workspace path and keep it for inspection after the run.

```sh
cmake --build build --target angaria_primer_22_trading angaria_config angaria_inspect
./build/angaria_config validate examples/primer/trading-release.toml
python3 -B examples/primer/run_trading_release.py \
  ./build/angaria_primer_22_trading ./build/angaria_inspect \
  examples/primer/trading-release.toml --workspace /tmp/angaria-release-walkthrough
```

The coordinator copies the TOML to the workspace, starts the roles, and checks their results. It exercises producer replacement, audit redelivery, and stable application identifiers. The recorded simulation accepts three orders, approves and executes the first two, and declines the third. Audit verifies eight unique application effects.

## Watch credit and recording capacity

Recorded orders use reliable Queues and Required acknowledgments. Receipt returns transport credit so the producer can send again. The consumer then acknowledges completed processing. The recorded publication remains available for replay subject to retention. The walkthrough uses a bounded Strategy producer log with room for four physical records. An operator sample reports the used and remaining records and the coordinator raises an alert while a record slot remains. The threshold belongs to the example. [Producer and Queue status](operator-inspection.md#observe-a-producer-or-queue)

The dedicated Audit telemetry Source uses the one-slot ephemeral Queue and has no processing acknowledgment. Audit leaves that slot full while the recorded orders complete. MarketData observes `QueueFull` on the next telemetry send. Audit then verifies the original bytes. A borrow holds the slot until Audit starts its next receive or explicitly closes the Source. This separates live telemetry credit from recorded order credit and retained storage. [Ephemeral Queue contract](ephemeral-queue.md)

On a running copy of this scenario, use the operator commands with the path to its `trading-session` directory.

```sh
session=/tmp/angaria-release-walkthrough/trading-session
./build/angaria_inspect --session "$session"
./build/angaria_inspect --producer-status "$session" Strategy
./build/angaria_inspect --queue-pressure "$session" TelemetryFeed
```

A telemetry pressure sample requires a live Queue mapping. Compare the reported generation ID before using changes in its sequence counters. Producer status and recorded Queue pressure validate a committed cut and their cost can grow with retained history. Use these commands for targeted diagnosis and set capacity alerts ahead of expected bursts. The file and record budgets include native publication framing, and publishing retries can consume additional records. [Configuration limits](configuration.md#tasks) · [Runtime measurement guide](public-runtime-performance.md)

## Stop and recover

The coordinator completes processing for the accepted recorded work before sending shutdown commands. Audit starts an empty recorded receive. The shutdown command requests stop and joins the receive before closing the Source. The coordinator confirms that the receive is active before sending the cancellation. It also restarts Audit and lets an idle receive time out before shutdown. Both paths close the endpoints and exit normally. A real application should first stop creating new work, then finish the Required tokens it can process and close any Source with unfinished work so replacement can recover it. Pass a stop token to a receive that may be waiting when shutdown starts. [Cancelable receive](endpoint-waits.md#receive-progress-and-borrows)

After shutdown, replay Audit’s accepted order sequences using the retained Session catalog.

```sh
./build/angaria_inspect --replay "$session" AuditOrders 1 3
```

Replay prints the original publication identities and schema values in Queue acceptance order. It reads recorded messages without issuing new deliveries. The coordinator checks those identities and verifies that replay of `TelemetryFeed` returns `HistoryUnavailable`. [Replay contract](operator-inspection.md#replay-an-accepted-sequence-range)

## Interpret the measurements

The qualification compares the earlier five-process example with this expanded workload on the same host and executable. Both verify the same recorded business outcomes. The expanded workload adds ephemeral operations, operator processes, a canceled receive and replay checks. Total walkthrough time includes setup and orchestration, so use the direct transport studies for send-to-delivery latency and completed-message throughput. [Walkthrough timing report](../benchmarks/results/milestone-10-trading-walkthrough/REPORT.md) · [Public transport measurements](public-runtime-performance.md)
