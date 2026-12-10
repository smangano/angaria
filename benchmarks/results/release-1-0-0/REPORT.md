# Angaria 1.0.0 release qualification

The measured 1.0.0 source was `a0e7a4e92e296b7642387e1a1df99964e3006b7b`. It contains the same runtime, test, example, and build sources as Milestone 10 staging `a6e2858f8ee1bc63840a3f23a8f9a09437c877ba` (0.10.15). The release candidate adds framework version metadata and release documentation. The dedicated runs use the staging build as a control to check for a repeatable change in transport behavior.

## Transport against nanomsg

Each saturated run used one producer, one consumer, and 64 Angaria Queue credits. The fixed workload measured 16,384 deliveries with 64-byte payloads. The mixed workload measured 8,192 deliveries with payloads of 64, 129, 511, and 1,024 bytes. The dedicated ARM64 hosts ran five interleaved trials per lane on the same hardware. Hosted Linux x86-64 ran six trials per lane for 1.0.0 and nanomsg. Linux ARM64 pinned the two actors to CPUs 120 and 121. The other cohorts used native scheduling. The archive records the actual allocation, compilers, and build flags. [Test environments](../../../docs/performance-environments.md)

| Platform | Operating system | CPU | Frequency | Memory |
| --- | --- | --- | --- | --- |
| macOS ARM64 | macOS 27.2 (26B123) | Apple M3 Ultra, 32 cores | Managed by macOS | 512 GiB |
| Linux ARM64 | Ubuntu 22.04.5 LTS | Arm Neoverse N1, 128 cores | Reported 1.0–2.6 GHz | 93.8 GiB visible |
| Hosted Linux x86-64 | Ubuntu 24.04 runner | AMD EPYC 9V74, 4 vCPUs | Unrecorded | Unrecorded |

Throughput counts completed deliveries. Delivery latency ends at receive. Required throughput also counts completion of processing acknowledgments. The Angaria runs retain accepted messages for replay. [Comparison scope](../../../docs/nanomsg-comparison.md)

![Angaria 1.0.0 and nanomsg throughput and delivery latency](transport.svg)

| Platform | Payload (bytes) | Transport | Verified throughput (thousand messages/s) | Delivery p99 (µs) |
| --- | --- | --- | ---: | ---: |
| macOS ARM64 | 64 fixed | Angaria None | 1,283.9 | 44.0 |
| macOS ARM64 | 64 fixed | Angaria Required | 846.1 | 211.0 |
| macOS ARM64 | 64 fixed | nanomsg | 952.3 | 625.0 |
| macOS ARM64 | 64–1,024 mixed | Angaria None | 557.7 | 76.0 |
| macOS ARM64 | 64–1,024 mixed | Angaria Required | 520.7 | 148.0 |
| macOS ARM64 | 64–1,024 mixed | nanomsg | 572.3 | 21.0 |
| Linux ARM64 | 64 fixed | Angaria None | 773.5 | 126.0 |
| Linux ARM64 | 64 fixed | Angaria Required | 466.3 | 211.6 |
| Linux ARM64 | 64 fixed | nanomsg | 564.9 | 24.9 |
| Linux ARM64 | 64–1,024 mixed | Angaria None | 321.3 | 296.6 |
| Linux ARM64 | 64–1,024 mixed | Angaria Required | 286.1 | 354.8 |
| Linux ARM64 | 64–1,024 mixed | nanomsg | 344.5 | 103.9 |
| Hosted Linux x86-64 | 64 fixed | Angaria None | 1,152.8 | 71.2 |
| Hosted Linux x86-64 | 64 fixed | Angaria Required | 699.0 | 127.7 |
| Hosted Linux x86-64 | 64 fixed | nanomsg | 384.2 | 43.9 |
| Hosted Linux x86-64 | 64–1,024 mixed | Angaria None | 491.1 | 147.3 |
| Hosted Linux x86-64 | 64–1,024 mixed | Angaria Required | 380.7 | 202.5 |
| Hosted Linux x86-64 | 64–1,024 mixed | nanomsg | 321.0 | 43.5 |

## Dedicated staging control

Percentages are medians of the changes from 0.10.15 to 1.0.0 within each paired round. A lower p99 or lower CPU time per message is an improvement. These runs qualify the release build. Timing variation should be read with the paired ranges in the platform summaries.

| Platform | Payload (bytes) | Acknowledgment | Throughput change | Delivery p99 change | Total CPU per message change |
| --- | --- | --- | ---: | ---: | ---: |
| macOS ARM64 | 64 fixed | None | -0.2% | +0.0% | +0.9% |
| macOS ARM64 | 64 fixed | Required | +2.4% | +11.6% | -1.3% |
| macOS ARM64 | 64–1,024 mixed | None | +5.1% | +4.2% | -2.2% |
| macOS ARM64 | 64–1,024 mixed | Required | +15.3% | -16.4% | -11.4% |
| Linux ARM64 | 64 fixed | None | +0.5% | +10.1% | -0.5% |
| Linux ARM64 | 64 fixed | Required | -0.7% | -7.6% | +0.8% |
| Linux ARM64 | 64–1,024 mixed | None | -12.4% | +110.5% | +14.1% |
| Linux ARM64 | 64–1,024 mixed | Required | +4.9% | -14.4% | -4.7% |

### Linux ARM64 mixed-payload None follow-up

Delivery p99 rose 110.5% in the first paired cohort and 44.1% in the repeat. Throughput changed -12.4% and -7.8%. In the repeat, individual p99 changes ranged from -50.7% to +260.5%. The same-binary control ran both lanes with the exact 1.0.0 executable. Its paired p99 changes ranged from -89.3% to +233.8%, with a median of -0.3%. The release and staging static libraries matched byte for byte in 54 of 55 object files. The remaining object uses the framework version when creating Session metadata, and the benchmark executable also records the version. The timed release executable showed a higher paired p99 in both cohorts for this workload. These checks leave the cause of the size of that difference unresolved. [Repeat](linux-arm64-transport-confirmation.json) · [Same-binary control](linux-arm64-same-binary-control.json)

## Composed application under pressure

Each platform interleaved six controls and six pressure runs. The producer used a bounded ephemeral telemetry Queue alongside the recorded path. The table gives paired changes under pressure. [Workload and guardrails](../milestone-10-release-qualification/REPORT.md)

| Platform | Recorded throughput change | Delivery p99 change | Scheduled delivery p99 change |
| --- | ---: | ---: | ---: |
| macOS ARM64 | -0.12% | +2.41% | +0.57% |
| Linux ARM64 | +0.00% | +2.10% | +3.03% |
| Hosted Linux x86-64 | -0.89% | +19.61% | +20.73% |

The dedicated Release suites passed **1,361 tests on macOS ARM64** and **1,376 tests on Linux ARM64**, including the 41 primer examples and the five-process walkthrough. Each suite skipped only the test requiring a disposable filesystem. Hosted Linux x86-64 passed that test separately on a private 12 MiB volume and completed the matched and composed benchmarks. [Hosted release qualification](https://github.com/smangano/angaria/actions/runs/48466741298)

## Restore and replay

The archive cohort `2026-12-09-angaria-1-0-0-a0e7a4e` preserves **213 transport attempts and 36 composed attempts**, command arguments, samples, stdout and stderr, and build and test records. The completed cohorts replay from the checksum-verified bundles. The Linux ARM64 bundle also retains an initial configure failure and the first measurement attempt, which could not use the requested actor CPUs because the launcher was pinned to a single core. [Archive checksum catalog](archive-catalog.json)

Set `ANGARIA_BENCHMARK_ARCHIVE` to this cohort's directory. Run the replay from the repository root.

```sh
archive=$(cd "${ANGARIA_BENCHMARK_ARCHIVE:?Set the archive directory}" && pwd -P)
(cd "$archive" && shasum -a 256 -c SHA256SUMS)
scratch=$(mktemp -d "${TMPDIR:-/tmp}/angaria-1-0-0-replay.XXXXXX")
study=benchmarks/results/milestone-10-release-qualification
for platform in macos-arm64 linux-arm64 linux-x86-64; do
  mkdir "$scratch/$platform"
  tar -xzf "$archive/$platform.tar.gz" -C "$scratch/$platform"
  python3 -B "$study/transport.py" verify "$scratch/$platform/measurements/transport" "$scratch/$platform-transport.json"
  python3 -B "$study/composed.py" verify "$scratch/$platform/measurements/composed" "$scratch/$platform-composed.json"
done
```

Replay the Linux ARM64 repeat and same-binary control using the same scratch directory.

```sh
mkdir "$scratch/follow-up" "$scratch/source"
tar -xzf "$archive/linux-arm64-follow-up.tar.gz" -C "$scratch/follow-up"
python3 -B "$study/transport.py" verify "$scratch/follow-up/transport-confirmation/transport" "$scratch/repeat.json"
git archive a0e7a4e92e296b7642387e1a1df99964e3006b7b | tar -xf - -C "$scratch/source"
control="$scratch/follow-up/same-binary-control/transport"
cp "$control/runner-source/transport.py" "$scratch/source/$study/transport.py"
python3 -B "$scratch/source/$study/transport.py" verify "$control" "$scratch/same-binary.json"
```

To regenerate the figure after replay, run `python3 -B "$study/render-transport.py" "$scratch/macos-arm64-transport.json" "$scratch/linux-arm64-transport.json" "$scratch/linux-x86-64-transport.json" "$scratch/transport.svg"` with Matplotlib installed.

Use the linked transport summaries to inspect matched changes, per-payload p99, CPU per message, and committed bytes. [macOS ARM64](macos-arm64-transport.json) · [Linux ARM64](linux-arm64-transport.json) · [Hosted Linux x86-64](linux-x86-64-transport.json)
