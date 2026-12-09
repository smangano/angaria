# Static and shared library qualification

Angaria 0.10.12 builds the same CMake target as a static archive with `BUILD_SHARED_LIBS=OFF` or a shared library with `BUILD_SHARED_LIBS=ON`. The static build is the baseline. Linkage can affect code generation and symbol resolution, so the focused comparison checks both paths.

## Native tests

| Dedicated environment | Static | Shared | Linked artifact |
|---|---|---|---|
| macOS ARM64 | 1,351 CTest entries, one opt-in skip | 1,351 entries, one opt-in skip | Mach-O ARM64 `libangaria.dylib` |
| Linux ARM64 | 1,366 CTest entries, one opt-in skip | 1,366 entries, one opt-in skip | ELF AArch64 `libangaria.so` |

Both strict Release configurations completed with zero failures in the final suites. The Linux shared test initially missed an EventFd notification assertion during one parallel run. The same test passed 20 isolated repetitions per linkage mode, and the serial shared suite passed. The original failure and reruns are retained. The opt-in disk-exhaustion test needs a disposable filesystem. The Linux libc PID interception guard applies to the static executable link.

## Focused runtime cycles

The existing diagnostics-enabled public runtime performance suite measures a same-process send and receive cycle, including acknowledgment in Required mode. The table gives the median of three run medians in nanoseconds per cycle, for zero or 128 prior messages.

| Dedicated environment | Acknowledgment | Prior messages | Static cycle (ns) | Shared cycle (ns) |
|---|---|---:|---:|---:|
| macOS ARM64 | None | 0 | 718.75 | 751.95 |
| macOS ARM64 | None | 128 | 692.55 | 720.54 |
| macOS ARM64 | Required | 0 | 983.24 | 980.47 |
| macOS ARM64 | Required | 128 | 980.79 | 973.30 |
| Linux ARM64 | None | 0 | 2,039.06 | 3,506.72 |
| Linux ARM64 | None | 128 | 2,041.56 | 2,263.75 |
| Linux ARM64 | Required | 0 | 3,018.60 | 3,117.66 |
| Linux ARM64 | Required | 128 | 3,079.84 | 3,155.78 |

All focused checks passed their allocation and resource-work assertions. The empty-history Linux None case saw the largest cycle cost increase. Its shared run medians spanned 2,454 to 3,993 ns. The warmed Linux None case increased about 11%. These diagnostics measure local cycle cost. They establish no interprocess throughput or latency result for shared linkage.

The systems, memory, and operating-system versions are in the [benchmark environment reference](../../../docs/performance-environments.md). macOS used Apple Clang 21.0.0 and Linux used GCC 11.4.0. Both builds used `-Wall -Wextra -Werror` and diagnostics, and both used the same test population except for the Linux static-only PID guard.

The archive catalog lists the original configure, build, linkage, test, and focused timing output under archive ID `2026-12-08-library-linkage-ffa7549`. All 56 payloads and both index files passed SHA-256 verification. Use the [archive restoration procedure](../README.md#restore-archived-evidence) with collection `library-linkage`. [Catalog](archive-catalog.json) · [Focused measurements](summary.json)
