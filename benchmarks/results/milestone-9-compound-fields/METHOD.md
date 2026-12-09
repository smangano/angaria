# Step 9.3 codec qualification

The [codec cost driver](../../compound_codec_cost.cpp) measures successful calls to `encode_into`, `decode`, and `validate`. The timed calls use prebuilt schemas and sample values. The costs measure warm in-process calls, including construction and destruction of one owning result for `decode`.

| Workload | Fields at the message level | Binary bytes | Contents |
| --- | ---: | ---: | --- |
| `words` | 8 | 64 | Eight `uint64` values. |
| `logical` | 10 | 64 | Six `uint64` values, one Boolean, one 16-bit mask, one closed byte enum, and 12 bytes of fixed ASCII. |
| `words-112` | 14 | 112 | Fourteen `uint64` values. |
| `compound` | 3 | 112 | Four `uint64` values in an array, a tuple that contains an array and a tuple, and a repeating group with two active rows in five slots. Each row contains a `uint64` and a tuple. |

Both releases run `words` and `logical` with identical fixtures and the same driver source. The matched baseline is merged **0.9.2** at `224c52675b3e99e1b61beb00f94b6b6b0e755049`. The expected direction for these controls is similar cost, since their wire bytes and validation rules stay the same. `words-112` and `compound` use just the new release. Their comparison measures two different workloads at equal encoded size. The nested workload visits Fields inside active rows, checks inactive slots, and builds owning arrays, tuples and rows on decode.

The runner rotates lane and operation order across nine rounds and retains all 54 attempts per host. For each operation, each attempt warms up for 50,000 calls and times 1,000,000 calls. An independent fingerprint for every fixture checks exact payload bytes. The driver also verifies the complete value round trip and agreement between caller-buffer and owning encoders. Each attempt preserves its arguments, exit status, stdout, and stderr. Paired percentages compare costs from the same round, with positive values indicating longer time per call.

Use Release libraries built with diagnostics and Cachegrind instrumentation disabled. The runner compiles one driver against each revision's public headers and static library using the compiler and Release flags checked against both CMake caches. It captures activity before and after timing. Linux ARM64 uses CPU 2 by default and macOS ARM64 uses the normal scheduler.

```sh
runner="$candidate/benchmarks/results/milestone-9-compound-fields/run-codec.sh"
bash "$runner" build "$candidate" "$baseline" "$candidate_release" "$baseline_release" "$evidence" "$host"
bash "$runner" time "$candidate" "$baseline" "$candidate_release" "$baseline_release" "$evidence" "$host"
```

After restoring the raw attempts, reproduce the summary with the same candidate source.

```sh
python3 -B "$candidate/benchmarks/results/milestone-9-compound-fields/codec-study.py" \
  verify "$evidence/timing" --commit "$measured_commit" --output "$replayed_summary"
```
