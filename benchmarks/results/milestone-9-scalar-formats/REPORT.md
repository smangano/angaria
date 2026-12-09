# Step 9.2 scalar format qualification

Framework **0.9.2** adds fixed Binary wide bit fields, date and time values, durations, application sequence numbers, and GUIDs. Native Session **5.10** admits the new Field definitions. The final measured revision is `9301d406906894c2d2a28494049814df26022114`. The initial implementation is `12e347dfa184dcd1f9c3ac4266cf1f1edeac50c9` and the dispatch-only experiment is `d8aa46e72b3f8610407f9031628c83166ff3a7d7`. All three use the merged **0.9.1** baseline `9c021726f593ea4a7aef35f1c1745b598e0cd7bf`. [Scalar wire and configuration contract](../../../docs/scalar-formats.md) · [Codec method](METHOD.md)

All three 0.9.2 revisions passed strict Release builds with `-Wall -Wextra -Werror` and runtime diagnostics enabled. The final candidate passed **1,289** tests on macOS ARM64 and **1,304** on Linux ARM64. Each host skipped the opt-in isolated disk-exhaustion test. The suites cover exact wire bytes, invalid temporal values, immutable Field identity, TOML v4, direct send admission, receive, replay, capture, inspection, the 128/129-byte staging boundary and overlapping inputs, and primer lesson 33.

## Codec costs and encoder follow-up

Each host measured three 54-attempt cohorts. The unchanged 64-byte fixtures compare the same Fields and exact payload bytes with 0.9.1. Times are medians of per-attempt averages, and paired changes compare costs within each round. Positive changes mean more time per call.

The first implementation increased eight-`uint64` `encode_into` cost by **15.1%** on each host. Its expanded `PayloadValue` moved from 40 to 48 bytes on macOS ARM64 and stayed at 40 bytes on Linux ARM64. Linux ARM64 showed the encoding overhead with the original 40-byte value size. Dispatching directly on the schema's validated storage base brought the macOS ARM64 cost to **10.0% below** 0.9.1, but increased Linux ARM64's cost to **30.0% above** 0.9.1. The Linux ARM64 mixed-fixture encoder also went from **13.1%** to **17.4%** slower than 0.9.1. The final implementation restores the original writer dispatch and uses a 128-byte stack buffer for small `encode_into` calls. Larger payloads still use heap-backed staging. The complete encoded result is staged before copying into the caller's buffer, including when input bytes overlap the destination. [macOS ARM64 dispatch experiment](mac-tuned-codec.json) · [Linux ARM64 dispatch experiment](neo-tuned-codec.json)

### Existing 64-byte Binary codec fixtures

| Host | Fixture | Operation | 0.9.1 (ns/call) | Final 0.9.2 (ns/call) | Median paired time change |
| --- | --- | --- | ---: | ---: | ---: |
| macOS ARM64 | `words` | `encode_into` | 52.47 | 30.67 | -41.4% |
| macOS ARM64 | `words` | `decode` | 64.09 | 56.12 | -12.5% |
| macOS ARM64 | `words` | `validate` | 2.79 | 2.58 | -0.6% |
| macOS ARM64 | `logical` | `encode_into` | 71.19 | 52.76 | -25.7% |
| macOS ARM64 | `logical` | `decode` | 113.99 | 106.93 | -6.3% |
| macOS ARM64 | `logical` | `validate` | 30.98 | 30.75 | -1.2% |
| Linux ARM64 | `words` | `encode_into` | 125.63 | 132.16 | +5.1% |
| Linux ARM64 | `words` | `decode` | 139.20 | 147.33 | +5.5% |
| Linux ARM64 | `words` | `validate` | 10.95 | 11.05 | +0.2% |
| Linux ARM64 | `logical` | `encode_into` | 177.16 | 177.32 | 0.0% |
| Linux ARM64 | `logical` | `decode` | 227.11 | 253.19 | +12.6% |
| Linux ARM64 | `logical` | `validate` | 68.09 | 74.73 | +10.5% |

On Linux ARM64, stack staging reduced the eight-word encoding overhead from **15.1%** on the first pin to **5.1%** over 0.9.1, about **6.5 ns per call**. Mixed-fixture encoding was within 1% of the baseline in all nine pairs. The mixed codec still costs **12.6% more to decode** and **10.5% more to validate**. On macOS ARM64, eight-word and mixed-fixture encoding costs fell **41.4%** and **25.7%**. These timings cover caller-buffered encoding. [macOS ARM64 final codec measurements](mac-final-codec.json) · [Linux ARM64 final codec measurements](neo-final-codec.json)

The new 112-byte fixture took **130.15 ns** to encode, **183.93 ns** to decode, and **56.45 ns** to validate on Linux ARM64, compared with **222.81 ns**, **219.80 ns**, and **10.98 ns** for 112 bytes of unsigned words in the same build. The two fixtures have different Field counts. The extended sample validates Gregorian dates and clocks, while plain words require only an exact-size check. The extended macOS ARM64 fixture took **38.37 ns**, **101.55 ns**, and **25.86 ns** respectively.

### Ordinary fixed-Binary direct IPC

Both hosts also measured 36 direct IPC runs for each 0.9.2 revision. The fixed Binary control exchanges 64-byte prebuilt frames through a recorded Queue with 64 credits or through nanomsg 1.3.0 IPC. Six rounds alternate adjacent revision order and rotate Angaria None, Angaria Required, and nanomsg. Each run preloads 8,192 messages, warms up with 4,096, and verifies 16,384 measured deliveries. Angaria Required also verifies acknowledgment. Delivery p99 is offer-to-receive latency. The timed path uses prebuilt frames, and the codec study measures typed encoding separately. The IPC table shows separate medians of the six runs per lane.

| Host | Profile | 0.9.1 completed throughput (k messages/s) | 0.9.2 completed throughput (k messages/s) | 0.9.1 delivery p99 (µs) | 0.9.2 delivery p99 (µs) |
| --- | --- | ---: | ---: | ---: | ---: |
| macOS ARM64 | Angaria None | 1419.31 | 1390.38 | 46.50 | 39.50 |
| macOS ARM64 | Angaria Required | 1006.63 | 1043.12 | 94.50 | 101.50 |
| macOS ARM64 | nanomsg | 887.47 | 861.67 | 21.50 | 16.50 |
| Linux ARM64 | Angaria None | 741.35 | 733.78 | 91.84 | 87.10 |
| Linux ARM64 | Angaria Required | 398.40 | 404.52 | 207.78 | 209.12 |
| Linux ARM64 | nanomsg | 538.69 | 541.02 | 10.82 | 19.06 |

The final Linux ARM64 paired throughput changes were **−0.8%** for Angaria None and **+1.8%** for Required. None delivery p99 improved **8.4%** in the paired median, with all six pairs lower. Required p99 was within **−2.0% to +3.4%** across the six pairs. macOS ARM64 paired throughput was **+0.1%** for None and **+3.1%** for Required, with individual pairs in both directions. The macOS ARM64 and Linux ARM64 nanomsg p99 ranges also spanned both directions. The final pre-timing macOS ARM64 snapshots reported no thermal warning, with roughly 85–86% CPU idle in their last interval. Linux ARM64 samples reported 100% aggregate CPU idle before the final IPC cohort. [macOS ARM64 final IPC measurements](mac-final-ipc.json) · [Linux ARM64 final IPC measurements](neo-final-ipc.json)

Test runs retained all stdout and stderr. The development macOS ARM64 attempts exposed test usage and obsolete fixture constants, which were fixed before timing. The first macOS ARM64 IPC launch hit a Bash 3 empty-array error. Its Linux ARM64 counterpart stopped at preflight when macOS archive metadata appeared as untracked files after transfer. Both launches were retained and rerun after correcting their setup. [Archive guide](ARCHIVE.md)

## Replay the measurements

[Restore and verify both archives](ARCHIVE.md), then run from the repository root with Python 3.10 or later. The SHA-256 ledger also covers both source archives and both follow-up Git bundles.

```sh
study="$PWD/benchmarks/results/milestone-9-scalar-formats"
raw="$study/raw"
mkdir -p "$PWD/build"
replay="$(mktemp -d "$PWD/build/m9-scalar-replay.XXXXXX")"
(cd "$raw/reproduction" && shasum -a 256 -c baseline.SHA256 && \
  shasum -a 256 -c candidate.SHA256 && shasum -a 256 -c tuned.SHA256)
(cd "$raw/final/reproduction" && shasum -a 256 -c final.SHA256)
tar --exclude='._*' -xzf "$raw/reproduction/candidate-source.tar.gz" -C "$replay"
head="$replay/source"
initial=$(cat "$raw/reproduction/candidate.commit")
tuned=$(cat "$raw/reproduction/tuned.commit")
test "$(git -C "$head" rev-parse HEAD)" = "$initial"
for phase in initial tuned final; do
  prefix="$raw"
  suffix=
  case "$phase" in
    initial) pin=$initial ;;
    tuned)
      pin=$tuned
      suffix=/tuned
      git -C "$head" fetch "$raw/reproduction/tuned.bundle" refs/heads/milestone-9-2
      git -C "$head" switch --detach FETCH_HEAD
      ;;
    final)
      prefix="$raw/final"
      pin=$(cat "$prefix/reproduction/final.commit")
      git -C "$head" fetch "$prefix/reproduction/final.bundle" refs/heads/milestone-9-2
      git -C "$head" switch --detach FETCH_HEAD
      ;;
  esac
  test "$(git -C "$head" rev-parse HEAD)" = "$pin"
  check="$head/benchmarks/results/milestone-9-scalar-formats/codec-study.py"
  ipc="$head/benchmarks/results/milestone-8-final-qualification/ordinary.py"
  for host in mac Linux ARM64; do
    evidence="$prefix/$host$suffix"
    codec_summary="$replay/$host-$phase-codec.json"
    python3 -B "$check" verify "$evidence/codec/timing" --commit "$pin" --output "$codec_summary"
    python3 -B "$ipc" --head-root "$head" verify "$evidence/ipc"
    cmp "$study/$host-$phase-codec.json" "$codec_summary"
    cmp "$study/$host-$phase-ipc.json" "$evidence/ipc/summary.json"
  done
done
```
