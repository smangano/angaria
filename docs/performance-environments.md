# Benchmark environments

Describe a benchmark system by its operating system, architecture, CPU model, available cores, clock information, and memory. A hardware configuration identifies the conditions of a measurement. Compare revisions within the same workload and system. Hosted and dedicated results can differ even when both use the same instruction set.

## Dedicated ARM64 configurations

| Environment | OS used for the linkage qualification | CPU and cores | CPU frequency | Memory |
|---|---|---|---|---:|
| macOS ARM64 | macOS 27.2, Darwin 27.2.0 | Apple M3 Ultra, 32 cores (24 performance and 8 efficiency) | Managed by the OS. The benchmark did not sample CPU frequency. | 512 GiB |
| Linux ARM64 | Ubuntu 22.04.5 LTS, Linux 5.15.0-203-generic | Arm Neoverse N1, 128 cores and 128 threads | Reported 1.0–2.6 GHz range, with boost disabled | 93.8 GiB visible to the OS |

Where a report pins processes to particular CPUs, the report's placement and worker count describe the workload. The table gives system capacity. Earlier cohorts can use different OS or compiler versions. Follow the corresponding report and retained metadata for the conditions of each historical measurement.

## Hosted configurations

Hosted Linux x86-64, Linux ARM64, and macOS ARM64 use the runner labels declared in the [native CI workflow](../.github/workflows/native-profiles.yml). A runner label identifies a platform class. Its exact CPU, virtual CPU count, image version, memory, and scheduling conditions can vary across allocations. Performance reports identify the allocation or link the corresponding build and timing metadata.

## Evidence and reproducibility

The [benchmark archive guide](../benchmarks/results/README.md) starts from a configured archive directory and the report's catalog. Archive-relative paths and original field values are retained identifiers used by the checksum and replay tools. The report's environment descriptions define the conditions for a new run. Include build mode, compiler, CPU placement, payload and Queue dimensions, and replay verification when comparing benchmark results.
