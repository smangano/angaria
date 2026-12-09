# Step 9.6 Compound serialization

Framework **0.9.6** adds `TextPayloadCodec`, which serializes and parses owning values in JSON, XML, CSV and plain text. Fixed arrays, tuples and active repeating-group rows round-trip in schema order. Field constraints still apply, and pooled text stays portable as text. Native Session format remains **5.13**. [Serialization contract](../../../docs/serialization.md) · [Primer lesson 37](../../../docs/primer.md#37-serialize-the-same-values-in-four-text-formats)

The measured revision is `b68aaacc03122e1c291588e739b67ef77f17d573`. Each host uses the Step 9.5 merge `53f6894d5c803fb7acc9b31b402a2c8f21410cd7` (framework 0.9.5) for the matched Binary guard. [Archive and restoration](ARCHIVE.md)

The first build on the GitHub macOS 15 runner showed that floating-point `std::from_chars` requires a macOS 26 deployment target. The updated codec uses width-specific C-locale conversion on macOS and sets the default floating-point environment for the duration of that conversion. It restores the caller’s floating-point modes and status flags afterward. The first native timings remain available with the original evidence and report. [Initial measurements](https://github.com/smangano/angaria/blob/ab22c9eec955acea1514e1143653f3e19cc7d329/benchmarks/results/milestone-9-serialization/REPORT.md)

The strict suites passed **1,337** tests on macOS ARM64 and **1,352** on Linux ARM64. Each skipped the opt-in disk-exhaustion test. Both ran the nine serialization tests and primer lesson 37. Coverage includes exact output bytes, compound values, scalar boundaries, Unicode, configured limits, and Field rules on pooled values.

## Method

Release builds use the same compiler and optimization flags on each host, with diagnostics disabled. Linux ARM64 pins the measurement process to CPU 2. macOS ARM64 uses native scheduling. Both record background activity around each benchmark group. The strict suites run with diagnostics enabled and warnings treated as errors. macOS ARM64 targets macOS 15 for the strict build.

The unchanged Binary controls use two 64-byte fixtures and nine paired attempts per fixture, with one million calls per operation. Encode writes to a caller buffer, decode returns owning values, and validation checks the Binary bytes. The expected direction is unchanged Binary cost. Candidate-only Words and Compound fixtures retain the larger 112-byte shape checks.

The new benchmark rotates five representations across ten cohorts. Each timed operation uses 50,000 calls after 5,000 warm-up calls. The driver compiles the schema before timing and checks independently authored output bytes and a full typed round trip before and after timing. Every representation carries the same four Fields: a 64-bit order ID, a floating-point price, a fixed ASCII tag with punctuation, and a repeating group containing two active rows of nested tuple values. Binary reserves room for a third row. Binary uses the owning encode and decode APIs in this comparison. Text formatting, parsing, escaping, and larger encodings are expected to cost more than Binary. These timings measure one codec call in a single process.

The last pre-timing samples on macOS ARM64 reported 80.55% idle CPU for the Binary guard and 80.43% for the serialization test, with no thermal warning. Four background Codex processes each used about one core. The macOS media analysis process used about 1.7 cores in the last samples. Linux ARM64 reported 100% idle at the precision of the pre-timing CPU samples.

## Matched Binary guard

The operation columns give each revision's cohort median in baseline → candidate order. The last column gives the median of the nine matched percentage changes for each operation. [macOS ARM64 results](mac-codec.json) · [Linux ARM64 results](neo-codec.json)

| Host | Binary fixture | Encode into buffer (ns/op) | Decode (ns/op) | Validate (ns/op) | Paired changes (encode, decode, validate) |
| --- | --- | ---: | ---: | ---: | ---: |
| macOS ARM64 | Words | 24.35 → 24.35 | 63.12 → 63.68 | 3.41 → 3.42 | +0.3%, +0.6%, 0.0% |
| macOS ARM64 | Logical | 54.45 → 54.02 | 123.08 → 123.70 | 26.38 → 26.66 | -1.0%, +0.7%, +1.5% |
| Linux ARM64 | Words | 74.16 → 74.06 | 171.61 → 173.12 | 11.12 → 11.15 | -0.1%, +0.8%, +0.4% |
| Linux ARM64 | Logical | 143.28 → 144.14 | 286.51 → 293.62 | 76.56 → 77.08 | +1.1%, +2.5%, +0.3% |

Linux ARM64's Logical Binary decode was slower in all nine pairs, with a median increase of 2.5% and separate lane medians of 286.51 and 293.62 ns/op. This reproduced the initial 2.5% increase. macOS ARM64's largest final paired change was Logical validation at +1.5%. Every other final paired median change was within 1.1%.

## Compound serialization cost

The five rows per host use the same typed values and show the encoded size and median time of one owning call. [macOS ARM64 results](mac-serialization.json) · [Linux ARM64 results](neo-serialization.json)

| Host | Representation | Encoded bytes | Serialize median (ns/op) | Parse median (ns/op) |
| --- | --- | ---: | ---: | ---: |
| macOS ARM64 | Binary | 33 | 104.0 | 225.1 |
| macOS ARM64 | JSON | 41 | 436.7 | 656.7 |
| macOS ARM64 | XML | 257 | 658.0 | 950.8 |
| macOS ARM64 | CSV | 47 | 507.0 | 703.7 |
| macOS ARM64 | Plain text | 73 | 558.1 | 730.1 |
| Linux ARM64 | Binary | 33 | 278.8 | 458.4 |
| Linux ARM64 | JSON | 41 | 910.7 | 1318.9 |
| Linux ARM64 | XML | 257 | 1317.6 | 2698.5 |
| Linux ARM64 | CSV | 47 | 1151.3 | 1509.4 |
| Linux ARM64 | Plain text | 73 | 1148.4 | 1563.8 |

JSON was the smallest and fastest text representation on both hosts. Its 41-byte output was eight bytes larger than the fixed Binary payload. On Linux ARM64, JSON took 0.91 µs to serialize and 1.32 µs to parse. XML used 257 bytes for the same values, including element tags and the escaped string token.

Linux ARM64's owning Binary serialization was sensitive to the operation order. The five final encode-first samples ran at 325–384 ns/op, and the five encode-second samples ran at 232–233 ns/op. The initial run also recorded slow encode-first samples and all five encode-second samples at 232–233 ns/op. The table gives the median across both orders.

## Replay the measurements

[Restore and verify the archive](ARCHIVE.md) before running these commands from the repository root.

```sh
study="$PWD/benchmarks/results/milestone-9-serialization"
raw="$study/raw"
mkdir -p "$PWD/build"
replay=$(mktemp -d "$PWD/build/m9-serialization-replay.XXXXXX")
(cd "$raw/reproduction" &&
  shasum -a 256 -c baseline.SHA256 &&
  shasum -a 256 -c candidate.SHA256 &&
  shasum -a 256 -c re2.SHA256)
tar -xzf "$raw/reproduction/candidate-source.tar.gz" -C "$replay"
source_tree="$replay/source"
pin=$(cat "$raw/reproduction/candidate.commit")
test "$(git -C "$source_tree" rev-parse HEAD)" = "$pin"
verifier="$source_tree/benchmarks/results/milestone-9-serialization"
for host in mac Linux ARM64; do
  python3 -B "$verifier/codec-study.py" verify "$raw/$host/codec" --commit "$pin" --output "$replay/$host-codec.json"
  python3 -B "$verifier/serialization-study.py" verify "$raw/$host/serialization" --commit "$pin" --output "$replay/$host-serialization.json"
  cmp "$study/$host-codec.json" "$replay/$host-codec.json"
  cmp "$study/$host-serialization.json" "$replay/$host-serialization.json"
done
```
