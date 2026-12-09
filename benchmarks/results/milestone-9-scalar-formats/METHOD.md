# Step 9.2 codec qualification

The [cost driver](../../scalar_codec_cost.cpp) measures successful operations on in-process Binary payloads. It compiles an owning codec from a fixture schema, prepares inputs and output outside the timed region, and checks exact round trips and equality between the caller-buffer and owning encoders. The measured operations are `encode_into`, owning `decode` including destruction of the returned values, and wire `validate`. They use the same fixed fixture within each run. The operation timings give average nanoseconds per completed call on warmed fixtures.

| Workload | Fields | Binary bytes | Purpose |
| --- | ---: | ---: | --- |
| `words` | 8 | 64 | Existing uint64-only control for the fixed-Binary path. |
| `logical` | 10 | 64 | Existing mix of six uint64s, a Boolean, a 16-bit mask, a closed byte enum, and 12 bytes of fixed ASCII. |
| `words-112` | 14 | 112 | Equal-byte uint64 control for the extended fixture in the candidate build. |
| `extended` | 9 | 112 | One Field of each new value alternative, with both wide masks, a leap-day date, UTC clock and date-time, UTC timestamp, microsecond duration, application sequence, and GUID. |

Revision comparisons use the same fixture and identical driver source compiled against each revision's headers and static library. The control baseline is the merged Step 9.1 revision `9c021726f593ea4a7aef35f1c1745b598e0cd7bf` (0.9.1). The script also compares the two 112-byte candidate fixtures. That contrast includes different Field counts and validation requirements, so it measures a workload difference. The expected revision result is similar cost for unchanged Fields, especially exact-size validation on the uint64-only fixture. The larger public value variant may affect materialization cost even for those Fields. The extended fixture exercises date and clock validation, so validation comparisons against unconstrained words include that additional work.

Run from clean, pinned baseline and candidate checkouts. Build `angaria` in Release with diagnostic and Cachegrind instrumentation disabled on each host. The driver uses the compiler recorded in both CMake caches. On Linux ARM64 its workers default to CPU 2. The macOS ARM64 workers use the native scheduler. The script records background activity and thermal state where available before and after timing.

```sh
runner="$candidate/benchmarks/results/milestone-9-scalar-formats/run-codec.sh"
bash "$runner" build "$candidate" "$baseline" "$candidate_release" "$baseline_release" "$evidence" "$host"
bash "$runner" time "$candidate" "$baseline" "$candidate_release" "$baseline_release" "$evidence" "$host"
```

Nine rounds each cover the six revision/workload lanes. The pair order and operation order rotate. Each operation runs 50,000 warmups and 1,000,000 measured calls per attempt. Every child has a separate original stdout and stderr file, a recorded invocation, and an exit result or failure diagnostic. The timing manifest identifies both source pins and the driver and binary fingerprints. The script checks all 54 original attempts for consistent fixture geometry and byte fingerprints within each workload. Summaries report median, minimum, maximum, and all aggregate samples and percentages. Paired percentages compare costs from the same round, with positive values indicating longer per-call time.

After restoring an archived cohort, reproduce its summary directly from the original process evidence.

```sh
python3 -B "$candidate/benchmarks/results/milestone-9-scalar-formats/codec-study.py" \
  verify "$evidence/timing" --commit "$measured_commit" --output "$replayed_summary"
```
