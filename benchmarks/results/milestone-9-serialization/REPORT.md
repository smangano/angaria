# Step 9.6 Compound serialization

Framework **0.9.6** adds `TextPayloadCodec`, which serializes and parses owning values in JSON, XML, CSV and plain text. Fixed arrays, tuples and active repeating-group rows round-trip in schema order. Field constraints still apply, and pooled text stays portable as text. Native Session format remains **5.13**. [Serialization contract](../../../docs/serialization.md) · [Primer lesson 37](../../../docs/primer.md#37-serialize-the-same-values-in-four-text-formats)

The measured revision is `b9e64e8ff0972494c4fb96b74b3791370c96cb27`. Each host uses the Step 9.5 merge `53f6894d5c803fb7acc9b31b402a2c8f21410cd7` (framework 0.9.5) for the matched Binary guard. [Archive and restoration](ARCHIVE.md)

The strict suites passed **1,336** tests on Mac Studio and **1,351** on Neo. Each skipped the opt-in disk-exhaustion test. Both ran the eight new serialization tests and primer lesson 37. Coverage includes exact output bytes, nested groups with unused rows, all supported scalar families, UTF-8 and XML references, configured limits, malformed input, and Field rules on pooled values. The archive includes the first development primer attempt, which caught a sample string that did not fill its declared ASCII width.

## Method

Release builds use the same compiler and optimization flags on each host, with diagnostics disabled. Neo pins the measurement process to CPU 2. Mac Studio uses native scheduling. Both record background activity around each benchmark group. The strict suites run with diagnostics enabled and warnings treated as errors.

The unchanged Binary controls use two 64-byte fixtures and nine paired attempts per fixture, with one million calls per operation. Encode writes to a caller buffer, decode returns owning values, and validation checks the Binary bytes. The expected direction is unchanged Binary cost. Candidate-only Words and Compound fixtures retain the larger 112-byte shape checks.

The new benchmark rotates five representations across ten cohorts. Each timed operation uses 50,000 calls after 5,000 warm-up calls. The driver compiles the schema before timing and checks independently authored output bytes and a full typed round trip before and after timing. Every representation carries the same four Fields: a 64-bit order ID, a floating-point price, a fixed ASCII tag with punctuation, and a repeating group containing two active rows of nested tuple values. Binary reserves room for a third row. Binary uses the owning encode and decode APIs in this comparison. Text formatting, parsing, escaping, and larger encodings are expected to cost more than Binary. These timings measure one codec call in a single process.

The last pre-timing samples on Mac Studio reported 84.9% idle CPU for the Binary guard and 86.0% for the serialization test, with no thermal warning. Four background Codex processes each used about one core. Neo reported 100% idle at the precision of the pre-timing CPU samples.

## Matched Binary guard

The operation columns give each revision's cohort median in baseline → candidate order. The last column gives the median of the nine matched percentage changes for each operation. [Mac Studio results](mac-codec.json) · [Neo results](neo-codec.json)

| Host | Binary fixture | Encode into buffer (ns/op) | Decode (ns/op) | Validate (ns/op) | Paired changes (encode, decode, validate) |
| --- | --- | ---: | ---: | ---: | ---: |
| Mac Studio | Words | 24.43 → 24.58 | 63.28 → 63.06 | 3.35 → 3.43 | -0.2%, +0.7%, +0.0% |
| Mac Studio | Logical | 53.97 → 54.08 | 122.75 → 122.32 | 26.26 → 26.66 | +1.0%, +0.2%, +2.3% |
| Neo | Words | 73.97 → 74.25 | 172.43 → 171.26 | 11.04 → 11.14 | +0.6%, 0.0%, +0.9% |
| Neo | Logical | 143.38 → 145.61 | 286.58 → 293.79 | 76.40 → 77.30 | +0.9%, +2.5%, +0.4% |

Neo's Logical decode was slower in all nine pairs, with a median increase of 2.5% and separate lane medians of 286.58 and 293.79 ns/op. Mac Studio's largest paired change was Logical validation at +2.3%, about 0.6 ns/op in the matched pairs. All other paired median changes were within 1.0%.

## Compound serialization cost

The five rows per host use the same typed values and show the encoded size and median time of one owning call. [Mac Studio results](mac-serialization.json) · [Neo results](neo-serialization.json)

| Host | Representation | Encoded bytes | Serialize median (ns/op) | Parse median (ns/op) |
| --- | --- | ---: | ---: | ---: |
| Mac Studio | Binary | 33 | 101.4 | 220.4 |
| Mac Studio | JSON | 41 | 431.0 | 645.3 |
| Mac Studio | XML | 257 | 644.9 | 950.3 |
| Mac Studio | CSV | 47 | 507.9 | 707.4 |
| Mac Studio | Plain text | 73 | 556.3 | 733.6 |
| Neo | Binary | 33 | 232.5 | 460.3 |
| Neo | JSON | 41 | 927.2 | 1310.0 |
| Neo | XML | 257 | 1316.1 | 2688.4 |
| Neo | CSV | 47 | 1154.3 | 1493.9 |
| Neo | Plain text | 73 | 1143.5 | 1534.7 |

JSON was the smallest and fastest text representation on both hosts. Its 41-byte output was eight bytes larger than the fixed Binary payload. On Neo, JSON serialization took about 0.93 µs and parsing took 1.31 µs. XML used 257 bytes for the same values, including the element tags and escaped string token.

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
for host in mac neo; do
  python3 -B "$verifier/codec-study.py" verify "$raw/$host/codec" --commit "$pin" --output "$replay/$host-codec.json"
  python3 -B "$verifier/serialization-study.py" verify "$raw/$host/serialization" --commit "$pin" --output "$replay/$host-serialization.json"
  cmp "$study/$host-codec.json" "$replay/$host-codec.json"
  cmp "$study/$host-serialization.json" "$replay/$host-serialization.json"
done
```
