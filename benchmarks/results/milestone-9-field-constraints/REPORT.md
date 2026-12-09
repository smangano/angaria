# Step 9.5 Field constraints and bit-mask operations

Framework **0.9.5** adds inclusive numeric bounds, whole-text patterns, units, and checked C++ bit-mask operations. A rule lives in the immutable Field definition and applies to values inside compound Fields. Existing wire widths and closed enumeration mappings retain their meanings. Native Session format **5.13** adds a Field metadata footer. [Field operations](../../../docs/field-operations.md) · [Primer lesson 36](../../../docs/primer.md#36-check-field-values-against-a-schema)

The final measured revision is `74e1c845be65e3286edebbd44f754e7b4eeddf59`. All comparisons use the Step 9.4 merge, `99c712d1e76f12b1dfa98b2d5e9609bf36a3258d`, as the same-host 0.9.4 baseline. The first measured candidate, `52cb9c91974819027b37e496a7bc5f93cf47301a`, also has complete strict and timing evidence from both hosts. [Archive and restore procedure](ARCHIVE.md)

Strict diagnostics-enabled suites passed **1,328** tests on macOS ARM64 and **1,343** on Linux ARM64. Both skipped the opt-in isolated disk-exhaustion test. Native tests cover exact Field identity, canonical metadata, constraints on typed values and wire bytes, nested delivery and replay, and capture inspection. Primer lesson 36 ran in both suites. The archive retains the development and first-pinned diagnostics, including an inspection fixture that still expected native format 5.12.

## Method

Release measurements use the same compiler and flags per host with diagnostics disabled. Linux ARM64 runs the paired benchmarks on CPU 2. macOS ARM64 uses the native scheduler. Both capture background activity before and after timing. Each flat control has nine paired attempts with one million calls per operation. The control fixtures and input bytes are identical across revisions.

The constraint driver uses three Fields with one signed integer, one unsigned integer above the exact integer range of a double, and a four-byte ASCII code. The 20-byte fixture is identical in all four lanes. Nine cohorts rotate the lanes and the order of encode, decode, and validation. Each timed phase has 200,000 calls after 20,000 warm-up calls. The codecs compile before timing, so the figures measure application encoding, decoding, and validation calls. Numeric rules are expected to add comparison cost and patterns to add match cost. The plain control checks the existing representations in the same candidate.

## Matched codec guard

Each cell gives the cohort median. The final column uses median changes from the nine matched pairs. Lower time is better. [macOS ARM64 results](mac-codec.json) · [Linux ARM64 results](neo-codec.json)

| Host | 64-byte fixture | Encode median (ns/op), 0.9.4 → 0.9.5 | Decode median (ns/op), 0.9.4 → 0.9.5 | Validate median (ns/op), 0.9.4 → 0.9.5 | Paired changes (encode, decode, validate) |
| --- | --- | ---: | ---: | ---: | ---: |
| macOS ARM64 | Words | 32.37 → 24.47 | 65.00 → 63.11 | 2.80 → 3.44 | -24.1%, -2.7%, +22.4% |
| macOS ARM64 | Logical | 60.72 → 54.96 | 124.24 → 121.99 | 25.93 → 26.24 | -9.6%, -1.9%, +1.2% |
| Linux ARM64 | Words | 142.27 → 74.24 | 169.31 → 172.01 | 10.85 → 11.13 | -47.2%, +1.6%, +2.4% |
| Linux ARM64 | Logical | 206.34 → 144.44 | 284.93 → 286.90 | 76.43 → 76.85 | -30.0%, +0.7%, +0.3% |

Before tuning, the paired Words encode cost rose 6.8% on macOS ARM64 and 9.1% on Linux ARM64, and Logical rose 4.8% and 5.5%. A second macOS ARM64 cohort reproduced the changes under quieter background conditions. The isolated Linux ARM64 comparison moved ordinary scalar work through the scalar encoder directly during caller-buffer staging. Across six alternating pairs, Words fell from 155.48 to 74.58 ns and Logical from 215.35 to 144.47 ns. The final revision retains that path and checks any additional constraints before copying staging bytes to the caller. [Initial macOS ARM64 results](mac-initial-codec.json) · [macOS ARM64 confirmation](mac-confirmation-initial-codec.json) · [Initial Linux ARM64 results](neo-initial-codec.json)

Final Words and Logical encode improved on both hosts. The remaining repeatable cost on macOS ARM64 is Words validation, which rose by about 0.64 ns per call. The absolute change is small because the Words fixture admits every bit pattern and exercises the codec's length and rule-presence checks. Linux ARM64 Logical validation was effectively unchanged.

## Focused constraint costs

The numeric lane applies both lower and upper bounds to the two integer Fields. The pattern lane matches the full ASCII code. The combined lane applies both kinds of rule. [macOS ARM64 results](mac-constraints.json) · [Linux ARM64 results](neo-constraints.json)

| Host | Rules in 20-byte fixture | Encode into buffer (ns/op) | Decode (ns/op) | Validate (ns/op) |
| --- | --- | ---: | ---: | ---: |
| macOS ARM64 | Plain | 20.5 | 60.1 | 9.5 |
| macOS ARM64 | Bounds | 30.0 | 70.1 | 18.2 |
| macOS ARM64 | Pattern | 44.6 | 84.5 | 30.3 |
| macOS ARM64 | Combined | 54.5 | 91.5 | 40.8 |
| Linux ARM64 | Plain | 52.9 | 112.9 | 25.4 |
| Linux ARM64 | Bounds | 80.7 | 163.1 | 56.1 |
| Linux ARM64 | Pattern | 138.4 | 208.6 | 95.3 |
| Linux ARM64 | Combined | 168.5 | 235.8 | 124.5 |

On Linux ARM64, numeric bounds added about 31 ns per validation, the pattern added about 70 ns, and the combined rules added about 99 ns. The fixture measures one short, compiled pattern. Pattern cost depends on the expression and the length of the matched text.

The last pre-guard macOS ARM64 sample reported 85.5% idle CPU with no thermal warning. Spotlight indexing was active in the first macOS ARM64 cohort and had subsided for the confirmation. Linux ARM64 reported 100% idle at the precision of the pre-timing samples. [Archive and restore procedure](ARCHIVE.md)

## Replay the measurements

[Restore and verify the archive](ARCHIVE.md) before running the following commands from the repository root.

```sh
study="$PWD/benchmarks/results/milestone-9-field-constraints"
raw="$study/raw"
mkdir -p "$PWD/build"
replay=$(mktemp -d "$PWD/build/m9-field-constraints-replay.XXXXXX")
(cd "$raw/reproduction" &&
  shasum -a 256 -c baseline.SHA256 &&
  shasum -a 256 -c candidate.SHA256 &&
  shasum -a 256 -c re2.SHA256)
tar -xzf "$raw/reproduction/candidate-source.tar.gz" -C "$replay"
source_tree="$replay/source"
pin=$(cat "$raw/reproduction/candidate.commit")
test "$(git -C "$source_tree" rev-parse HEAD)" = "$pin"
verifier="$source_tree/benchmarks/results/milestone-9-field-constraints"
for host in mac Linux ARM64; do
  python3 -B "$verifier/codec-study.py" verify "$raw/$host/codec" --commit "$pin" --output "$replay/$host-codec.json"
  python3 -B "$verifier/constraint-study.py" verify "$raw/$host/constraints" --commit "$pin" --output "$replay/$host-constraints.json"
  cmp "$study/$host-codec.json" "$replay/$host-codec.json"
  cmp "$study/$host-constraints.json" "$replay/$host-constraints.json"
done
initial_pin=$(cat "$initial_study/raw/reproduction/candidate.commit")
for host in mac Linux ARM64 mac-confirmation; do
  python3 -B "$initial_study/codec-study.py" verify "$initial_study/raw/$host/codec" --commit "$initial_pin" --output "$replay/$host-initial-codec.json"
  python3 -B "$initial_study/constraint-study.py" verify "$initial_study/raw/$host/constraints" --commit "$initial_pin" --output "$replay/$host-initial-constraints.json"
  cmp "$study/$host-initial-codec.json" "$replay/$host-initial-codec.json"
  cmp "$study/$host-initial-constraints.json" "$replay/$host-initial-constraints.json"
done
python3 - "$raw/neo-encode-experiment/receipt" <<'PYTHON'
import json
from pathlib import Path
from statistics import median
import sys

receipt = Path(sys.argv[1])
for fixture in ("words", "logical"):
    for lane in ("previous", "candidate"):
        rows = [json.loads((receipt / f"{i}-{fixture}-{lane}.json").read_text()) for i in range(6)]
        values = [row["elapsed_ns"]["encode_into"] / row["operations"] for row in rows]
        print(f"{fixture} {lane} {median(values):.2f} ns/op")
PYTHON
```
