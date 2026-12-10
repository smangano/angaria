# Step 9.7 Milestone 9 native qualification

Framework **0.9.7** qualifies the payload labels, structured Fields, text pools, Field rules, and text representations introduced in Steps 9.1–9.6. The [qualification review](../../../docs/milestones/milestone-9-native-qualification.md) describes the supported paths and links the runnable examples. The measured candidate is `137dba6d19581914d68a393be6e0cfe843733966`. The runtime and Binary layouts come from the merged Step 9.6 implementation.

The strict diagnostics-enabled suites include an archive-to-text scenario that resolves the original schema and pool, round-trips a nested captured value through all four text formats, reproduces the Binary payload, and rejects a whole-Field pattern violation. Lesson 37 round-trips an ordered group with a tuple in each active row. macOS ARM64's strict build targets macOS 15.

The strict suite passed **1,337** tests on macOS ARM64 and **1,352** on Linux ARM64. Each skipped the opt-in filesystem-exhaustion test. The verified timing corpus contains **384 attempts** across both hosts, including the separate 36-attempt macOS ARM64 fixed-Binary confirmation. [Archive and replay](ARCHIVE.md)

## Method

Release timings use matching compiler and optimization settings on each host, with diagnostics disabled. macOS ARM64 uses its native scheduler. Linux ARM64 restricts fixed delivery to CPUs 2 and 3, pins the mixed-payload producer and consumer to CPUs 2 and 3 respectively, and runs the focused cases on CPU 2. Each group records background activity before and after timing.

The fixed Binary guard uses unpaced 64-byte messages, 64 credits, 8,192 prefill messages, 4,096 warm-up messages, and 16,384 verified measured deliveries per attempt. Six alternating revision pairs per profile cover Angaria None, Angaria Required, and nanomsg 1.3.0. The fixed baseline is the Milestone 8 integration build at `506fe3f92ae038325bfb50965675838c4a4e0e49` (0.8.7). Delivery p99 measures logical send start to successful receive return. Completed throughput measures verified deliveries over the measurement interval. The Required lane also validates acknowledgment independently.

The mixed-length guard uses the same 0.8.7 baseline and cycles through 64, 129, 511, and 1,024 bytes. Each lane uses 512 warm-up and 8,192 measured messages with 64 credits. Five rotating rounds cover the generic bounded bytes baseline and candidate, the two candidate labels, and nanomsg. The verifier checks the received label and exact bytes, timing and identity evidence, and producer-log byte totals. All Angaria mixed lanes use reliable direct delivery with acknowledgment disabled. The expected result is comparable cost for each label on the same bytes.

The focused study reruns the same 64-byte Words and Logical Binary fixtures against the final measured 0.9.6 revision `b68aaacc03122e1c291588e739b67ef77f17d573`. The expected direction is stable cost. The 112-byte Words and Compound lanes show a within-candidate shape comparison. The pool and text collectors repeat the Step 9.4 and Step 9.6 fixtures. Each text attempt checks a full typed round trip and independently authored output bytes. Text format costs include framing, escaping, and materialization. These are codec-call timings.

## Fixed Binary delivery

Each cell shows the median over its cohort. Revision changes use the six matched pairs. [macOS ARM64](mac-fixed.json) · [Linux ARM64](neo-fixed.json)

| Host | Profile | Completed throughput (k messages/s), 0.8.7 → 0.9.7 | Paired change | Delivery p99 (µs), 0.8.7 → 0.9.7 | Paired change |
| --- | --- | --- | --- | --- | --- |
| macOS ARM64 | Angaria None | 1407.81 → 1357.60 | +0.2% | 32.50 → 40.00 | +18.3% |
| macOS ARM64 | Angaria Required | 1045.52 → 1052.80 | +0.8% | 100.00 → 96.50 | -4.2% |
| macOS ARM64 | nanomsg | 870.24 → 945.26 | +3.4% | 16.00 → 15.50 | +3.3% |
| Linux ARM64 | Angaria None | 724.15 → 724.20 | +0.6% | 98.98 → 90.06 | -7.8% |
| Linux ARM64 | Angaria Required | 394.51 → 398.43 | +0.7% | 213.72 → 211.06 | -0.9% |
| Linux ARM64 | nanomsg | 541.69 → 543.16 | -0.1% | 19.90 → 14.66 | -24.6% |

Linux ARM64's completed throughput changed by +0.6% for None and +0.7% for Required by paired median. None delivery p99 fell by 7.8% and Required by 0.9%. The checked None split shows a paired p99 change of −0.36 µs through send return and −7.88 µs from send return to receive return. The latter interval includes Queue residence, scheduling, and receive work. The split percentiles are computed separately. [Fixed-tail analysis](fixed-tails.json)

The first macOS ARM64 None cohort showed an 18.3% paired p99 increase. The repeat reversed that direction to −6.0%, with both revision medians at 36.5 µs. Its paired throughput change was −0.9%. In the first cohort the send-call p99 was 2 µs on both revisions, and the paired post-send p99 rose by 6 µs. In the repeat the paired post-send p99 fell by 1.5 µs. macOS ARM64's last samples before the two fixed cohorts were 86.60% and 85.67% idle, with Codex helpers active and no thermal warnings. Linux ARM64's interval samples before fixed timing showed 100% aggregate idle at the sampling precision. [macOS ARM64 confirmation](mac-fixed-confirmation.json)

## Mixed-length bounded delivery

Each value is the median of five attempts. [macOS ARM64](mac-mixed.json) · [Linux ARM64](neo-mixed.json)

| Host | Lane | Completed throughput (k messages/s) | Delivery p99 (µs) |
| --- | --- | --- | --- |
| macOS ARM64 | 0.8.7 OpaqueBytes | 368.74 | 50.00 |
| macOS ARM64 | 0.9.7 OpaqueBytes | 361.02 | 50.00 |
| macOS ARM64 | 0.9.7 FIX TagValue | 362.54 | 60.00 |
| macOS ARM64 | 0.9.7 SBE | 357.29 | 52.00 |
| macOS ARM64 | nanomsg | 373.55 | 33.00 |
| Linux ARM64 | 0.8.7 OpaqueBytes | 331.57 | 365.44 |
| Linux ARM64 | 0.9.7 OpaqueBytes | 316.10 | 152.32 |
| Linux ARM64 | 0.9.7 FIX TagValue | 327.38 | 151.20 |
| Linux ARM64 | 0.9.7 SBE | 332.70 | 306.68 |
| Linux ARM64 | nanomsg | 343.14 | 132.48 |

Each Angaria attempt committed 5,431,296 producer-log bytes, including warm-up. On Linux ARM64, current generic bounded bytes completed 2.4% fewer messages per second by paired median than 0.8.7, with all five pairs slower. Paired delivery p99 fell by 57.8%, with changes ranging from −59.4% to +2.5%. Against the current generic lane, paired throughput rose by 2.1% for FIX TagValue and 3.8% for SBE. Paired delivery p99 was +0.6% and +1.0% respectively. The five SBE p99 changes ranged from −59.1% to +152.0%, which explains the difference between the paired change and the separate medians in the table. Both labels carry the same byte workload and commit the same amount of data.

## Binary codec and text pool costs

The matched Binary columns give paired median changes from 0.9.6 to 0.9.7. The pool columns give the 0.9.7 cohort medians. [macOS ARM64 Binary](mac-codec.json) · [Linux ARM64 Binary](neo-codec.json) · [macOS ARM64 pools](mac-pool.json) · [Linux ARM64 pools](neo-pool.json)

| Host | 64-byte Binary fixture | Encode into buffer | Decode | Validate |
| --- | --- | --- | --- | --- |
| macOS ARM64 | Words | -1.7% | -0.5% | +0.7% |
| macOS ARM64 | Logical | +0.2% | +0.1% | +0.2% |
| Linux ARM64 | Words | 0.0% | +0.1% | +0.3% |
| Linux ARM64 | Logical | 0.0% | -0.1% | +0.4% |

| Host | Encode into buffer (ns/op) | Decode (ns/op) | Validate (ns/op) | Duplicate string intern (ns/op) | Duplicate symbol intern (ns/op) |
| --- | --- | --- | --- | --- | --- |
| macOS ARM64 | 91.2 | 99.1 | 40.1 | 56.6 | 30.4 |
| Linux ARM64 | 325.2 | 223.9 | 102.4 | 236.9 | 86.0 |

The matched flat operations stayed within 1.8% on macOS ARM64 and 0.5% on Linux ARM64 by paired medians. The earlier Step 9.6 increase in Linux ARM64 Logical decode was measured against 0.9.5. [Step 9.6 Binary guard](../milestone-9-serialization/REPORT.md#matched-binary-guard)

Fresh pool interning includes synchronization and publication of new native entries. Median fresh string and symbol times were 18.17 and 18.66 µs/op on macOS ARM64 and 6.87 and 6.81 µs/op on Linux ARM64. The pool fixture uses 12 encoded bytes for a preinterned 15-byte symbol and 73-byte UTF-8 string.

## Compound text serialization

Each row uses the same typed values including the two active rows of nested tuple data. [macOS ARM64](mac-serialization.json) · [Linux ARM64](neo-serialization.json)

| Host | Representation | Encoded bytes | Serialize median (ns/op) | Parse median (ns/op) |
| --- | --- | --- | --- | --- |
| macOS ARM64 | Binary | 33 | 102.4 | 220.4 |
| macOS ARM64 | JSON | 41 | 432.6 | 655.9 |
| macOS ARM64 | CSV | 47 | 508.9 | 709.6 |
| macOS ARM64 | Plain text | 73 | 556.4 | 726.5 |
| macOS ARM64 | XML | 257 | 662.8 | 948.9 |
| Linux ARM64 | Binary | 33 | 291.0 | 458.2 |
| Linux ARM64 | JSON | 41 | 922.2 | 1317.7 |
| Linux ARM64 | CSV | 47 | 1147.9 | 1506.2 |
| Linux ARM64 | Plain text | 73 | 1142.9 | 1564.9 |
| Linux ARM64 | XML | 257 | 1310.7 | 2685.3 |

JSON was the fastest and smallest text representation on both hosts for this fixture. Its 41-byte encoded size compares with 33 bytes for the fixed Binary payload, which reserves space for a third group row. Linux ARM64 JSON took about 0.92 µs to serialize and 1.32 µs to parse.

## Replay the measurements

[Restore and verify the archive](ARCHIVE.md), then run these commands from the repository root.

```sh
study="$PWD/benchmarks/results/milestone-9-final-qualification"
raw="$study/raw"
mkdir -p "$PWD/build"
replay=$(mktemp -d "$PWD/build/m9-final-qualification-replay.XXXXXX")
(cd "$raw/reproduction" &&
  shasum -a 256 -c BASES.SHA256 &&
  shasum -a 256 -c HEAD.SHA256 &&
  shasum -a 256 -c re2.SHA256)
tar -xzf "$raw/reproduction/candidate-source.tar.gz" -C "$replay"
source_tree="$replay/source"
pin=$(cat "$raw/reproduction/head.commit")
test "$(git -C "$source_tree" rev-parse HEAD)" = "$pin"
verifier="$source_tree/benchmarks/results/milestone-9-final-qualification/study.py"
fixed="$source_tree/benchmarks/results/milestone-8-final-qualification/ordinary.py"
for host in mac Linux ARM64; do
  python3 -B "$fixed" --head-root "$source_tree" verify "$raw/$host/fixed"
  cmp "$study/$host-fixed.json" "$raw/$host/fixed/summary.json"
  for lane in mixed codec pool serialization; do
    python3 -B "$verifier" "$lane" verify "$raw/$host/$lane" --commit "$pin" \
      --output "$replay/$host-$lane.json"
    cmp "$study/$host-$lane.json" "$replay/$host-$lane.json"
  done
done
python3 -B "$fixed" --head-root "$source_tree" verify "$raw/mac/fixed-confirmation"
cmp "$study/mac-fixed-confirmation.json" "$raw/mac/fixed-confirmation/summary.json"
python3 -B "$source_tree/benchmarks/results/milestone-8-final-qualification/neo_tail_analysis.py" \
  "$raw/mac/fixed" "$raw/mac/fixed-confirmation" "$raw/neo/fixed" \
  --profile public-send-recorded --profile public-send-acknowledged --output "$replay/fixed-tails.json"
cmp "$study/fixed-tails.json" "$replay/fixed-tails.json"
```
