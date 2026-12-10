# Wait-site yield cadence evidence

The cohort `2026-12-09-yield-wait-sites-f8e64a5` preserves **1,300 timed trials and 15,974,400 deliveries**, plus 150 smoke trials and 45 timed macOS owning-send confirmation trials (737,280 deliveries). The host bundles contain the unchanged workload planner, build and link commands, captured stdout and stderr, original timing samples and credit observations, and host load snapshots. The sweep used the [previous benchmark helper](../queuefull-yield-after-n/REPORT.md) on the PR #133 runtime at `f8e64a5`. Each probe rewrites just the targeted yield loops in an archived source overlay and links the replacement objects with the original Release static library. The archived probe source and compiler records identify the exact changes. [Checksum catalog](evidence.json)

## Hosts and workloads

| Dedicated host | OS | Processor | RAM | Compiler |
| --- | --- | --- | ---: | --- |
| macOS ARM64 | macOS 27.2 (26B123) | Apple M3 Ultra, 32 physical cores | 512 GiB | Apple Clang 21.0.0 |
| Linux ARM64 | Ubuntu 22.04.5 LTS | ARM Neoverse-N1, 128 physical cores, up to 2.60 GHz | 93 GiB visible to the OS | GCC 11.4.0 |

Linux workers were pinned to CPUs 120 and 121, with the coordinator on 122. macOS used native scheduling. System indexing occupied about one core during the macOS run. The raw archive contains before and after process listings. Both builds used matching Release warnings and optimization flags with diagnostics disabled.

- **Ephemeral consumer polling.** 16,384 deliveries in a 64-byte saturated stream. Measure one credit with the producer held at N = 1 and again at N = 4. Use a 64-credit case with producer N = 1 to check deeper queues.
- **Recorded application retries.** 16,384 delivered 64-byte messages at saturation. Sweep the buffered and owning retry loops at one credit in None and Required. The buffered Required run also has a 64-credit case.
- **Timed runtime receive.** 4,096 measured messages in eight-message bursts every 500 µs at 64 credits. The sparse cases cover ephemeral, recorded None, and recorded Required. The recorded None saturation control uses 16,384 messages. Only the yield inside timed receive changes. First-message delivery latency uses the actual logical offer timestamp. The scheduled first-message metric includes any producer lateness.
- **Native Spin credit waits.** 8,192 measured messages with one credit and a consumer release scheduled every 20 µs. Cover recorded None and Required. Required also has a 64-credit saturated check. The collector brackets credit return against the successful receive call and reports the upper bound from credit return to send acceptance. The producer's mutex acquisition retry is outside the experiment.

Each primary case had ten interleaved rounds and each control case had five. Every round included N = 1, 2, 3, 4, and a separate N = 1 repeat. Each full attempt drained 1,024 warmup messages before measurement. Counters for application retries and immediate empty receives come from verified samples. The timed probes preserve the existing cancellation and deadline checks, and the replay verifies data integrity, accounting, and original command arguments. The probe binary itself is an experimental tool.

## Restore and replay

Point `ANGARIA_BENCHMARK_ARCHIVE` to this archived cohort. From the repository root with Python and Matplotlib installed, replay the original inputs before regenerating the tables or figures.

```sh
archive=$(cd "${ANGARIA_BENCHMARK_ARCHIVE:?Set the archive directory}" && pwd -P)
(cd "$archive" && shasum -a 256 -c SHA256SUMS)
scratch=$(mktemp -d "${TMPDIR:-/tmp}/angaria-wait-replay.XXXXXX")
for platform in macos-arm64 linux-arm64; do
  mkdir "$scratch/$platform"
  tar -xzf "$archive/$platform.tar.gz" -C "$scratch/$platform"
  for cohort in smoke full; do
    python3 -B "$scratch/$platform/study.py" replay "$PWD" "$scratch/$platform/$cohort" --jobs 6
  done
done
mkdir "$scratch/confirmation"
tar -xzf "$archive/macos-arm64-owning-confirmation.tar.gz" -C "$scratch/confirmation"
python3 -B "$scratch/confirmation/confirm-owning.py" replay "$PWD" \
  "$scratch/confirmation/confirmation" --jobs 6
mkdir "$scratch/report"
python3 -B benchmarks/results/wait-site-yield-cadence/render_wait_sites.py \
  "$scratch/macos-arm64/full/verified.json" "$scratch/linux-arm64/full/verified.json" "$scratch/report" \
  --confirmation "$scratch/confirmation/confirmation/verified.json"
```

[Findings](FINDINGS.md) · [All benchmark tables and graphs](REPORT.md)
