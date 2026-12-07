# Step 9.1 payload label qualification

Framework **0.9.1** adds declared FIX TagValue and SBE labels to bounded byte schemas. The workload sends the same synthetic mixed-length byte sequences under each label. The application remains responsible for encoding and interpretation. The measured candidate is `21b6d5f3e5d04c54cd8a2b38ed8e9106b8f65e81`. Its same-host reference is the **0.8.7** build at `506fe3f92ae038325bfb50965675838c4a4e0e49`. [Label contract](../../../docs/labeled-payloads.md)

Two processes exchange frames cycling through 64, 129, 511, and 1,024 bytes, with 512 warmup messages and 8,192 measured messages. Angaria uses one reliable direct Queue with 64 credits and acknowledgment disabled. The same candidate also runs the classic nanomsg 1.3.0 IPC delivery control. Each host runs five rotations of five lanes, so all lanes occupy every order position once. Each new Angaria lane verifies the received header label before recording completion. The verifier reconstructs the expected payload bytes independently and checks the timing and identity sidecars and producer log totals.

Delivery p99 measures the producer's logical send start through the consumer's successful receive return. Throughput counts verified completions through the measurement interval. Neo pins the producer and consumer to CPUs 2 and 3 respectively. Mac Studio uses its normal scheduler. The expected outcome is comparable throughput and delivery p99 across the three 0.9.1 Angaria lanes, with identical log byte counts.

## Results

Strict Release builds with diagnostics and `-Wall -Wextra -Werror` passed **1,274 tests** on Mac Studio and **1,289** on Neo. One opt-in disk-exhaustion test was skipped per host. The new cases cover schema registration and attachment, malformed format words, label mismatch and oversize, retry, direct and ephemeral delivery, Publishing after replacement, inspection, portable records, and recorded replay. The primer walkthrough includes both labels.

| Host and cohort | Lane | Completed throughput (k messages/s) | Delivery p99 (µs) |
| --- | --- | ---: | ---: |
| Neo | 0.8.7 opaque | 306.46 | 378.56 |
| Neo | 0.9.1 opaque | 310.12 | 177.28 |
| Neo | 0.9.1 FIX TagValue | 315.50 | 195.68 |
| Neo | 0.9.1 SBE | 306.86 | 308.48 |
| Neo | nanomsg | 291.58 | 46.08 |
| Mac Studio initial | 0.8.7 opaque | 369.88 | 48.0 |
| Mac Studio initial | 0.9.1 opaque | 426.80 | 47.0 |
| Mac Studio initial | 0.9.1 FIX TagValue | 360.44 | 40.0 |
| Mac Studio initial | 0.9.1 SBE | 350.88 | 40.0 |
| Mac Studio initial | nanomsg | 382.96 | 37.0 |
| Mac Studio repeat | 0.8.7 opaque | 364.85 | 41.0 |
| Mac Studio repeat | 0.9.1 opaque | 380.26 | 39.0 |
| Mac Studio repeat | 0.9.1 FIX TagValue | 357.50 | 45.0 |
| Mac Studio repeat | 0.9.1 SBE | 358.75 | 37.0 |
| Mac Studio repeat | nanomsg | 390.63 | 42.0 |

Each value is the median of five attempts. All Angaria lanes committed **5,431,296 bytes** per attempt, including warmup. Neo's median paired throughput changes against 0.9.1 opaque bytes were **−2.2%** for FIX TagValue and **−1.0%** for SBE. Both paired ranges crossed zero. The label p99 paired changes ranged from −55.0% to +122.8% for FIX TagValue and −58.3% to +100.8% for SBE. The independent nanomsg lane provides a transport reference. [Neo samples summary](neo-summary.json)

The first Mac Studio cohort showed lower label throughput, with median paired changes of −18.2% for FIX TagValue and −15.8% for SBE. In the repeat those changes narrowed to **−0.6%** and **−6.2%**, with paired ranges that crossed zero in both cohorts. Mac Studio had 85.4–86.7% idle CPU in interval samples before the first timed cohort and about 86% before the repeat, with Codex helpers active. Neo reported 100% aggregate idle in its interval samples. Both Mac cohorts are retained. [Mac Studio initial](mac-summary.json) · [Mac Studio repeat](mac-confirmation-summary.json)

The measured Linux throughput and log sizes are comparable across the tested labels. Delivery tails move in both directions across individual matched rounds. The narrower repeat on Mac Studio leaves a possible local throughput cost for SBE under this workload. [Readback and replay evidence](ARCHIVE.md)

## Replay the evidence

Restore the [archive](ARCHIVE.md) and run from the repository root with Python 3.10 or later.

```sh
study="$PWD/benchmarks/results/milestone-9-payload-labels"
raw="$study/raw"
mkdir -p "$PWD/build"
replay="$(mktemp -d "$PWD/build/m9-1-replay.XXXXXX")"
(cd "$raw/reproduction" && shasum -a 256 -c SOURCE.SHA256)
tar -xzf "$raw/reproduction/candidate-source.tar.gz" -C "$replay"
pin=$(cat "$raw/reproduction/candidate.commit")
test "$(git -C "$replay/source" rev-parse HEAD)" = "$pin"
for host in mac neo mac-confirmation; do
  python3 -B "$replay/source/benchmarks/results/milestone-9-payload-labels/study.py" verify \
    "$raw/$host/timing" --commit "$pin" --output "$replay/$host-summary.json" || exit
  cmp "$study/$host-summary.json" "$replay/$host-summary.json" || exit
done
```
