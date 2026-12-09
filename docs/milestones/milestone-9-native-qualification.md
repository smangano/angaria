# Milestone 9 native qualification

Step **9.7**, framework **0.9.7**, qualifies the structured Fields, payload labels, pools, and serialization shipped in Steps 9.1–9.6. The release uses native Session format **5.13**, TOML configuration through version **7**, producer log format **3.3**, and portable message-record encoding **1**. Create fresh Sessions when moving from an older native format. [Native layout](../mapped-format.md) · [Configuration](../configuration.md) · [Portable records](../message-record.md)

## Choose a message representation

| Application need | Public behavior | Runnable example |
| --- | --- | --- |
| Carry an existing byte encoding | Register `bounded_bytes` with a maximum and choose OpaqueBytes, FIX TagValue, or SBE. Angaria preserves the declared label and the exact length and bytes. The application encodes and interprets the span. | [32. Carry FIX TagValue and SBE bytes](../primer.md#32-carry-fix-tagvalue-and-sbe-bytes) |
| Share a fixed typed layout | Register the exact ordered Fields, including dates and times, bit masks, GUIDs, and nested arrays, tuples, and groups. Repeating groups carry their active count and reserve their declared maximum in Binary. | [33. Fixed-width scalars](../primer.md#33-encode-dates-times-and-other-fixed-width-scalars) · [34. Compound Fields](../primer.md#34-combine-arrays-tuples-and-repeating-groups) |
| Share stable references to text | Intern text in the Session's symbol or string pool. Each Binary reference is valid in its original Session. Decoded owning values carry the text and can outlive the pool. | [35. Share text with Symbols and UTF-8 strings](../primer.md#35-share-text-with-symbols-and-utf-8-strings) |
| Validate values at the schema boundary | Declare numeric bounds or whole-text patterns on supported Fields. Rules also apply to nested values. Units describe a value, and a closed enumeration allows the registered values and labels. | [36. Check Field values against a schema](../primer.md#36-check-field-values-against-a-schema) |
| Exchange owning values as text | Use `TextPayloadCodec` with the exact fixed Binary schema. It represents active rows and applies Field rules across JSON, XML, CSV, and plain text. | [37. Serialize nested records in four text formats](../primer.md#37-serialize-the-same-values-in-four-text-formats) |

## Check delivery and retained records

- Native delivery uses the exact registered schema. With recorded direct delivery and Publishing, retained payloads can be captured, inspected, and replayed. Dedicated ephemeral Queues support live delivery within their generation. [Runtime admission](../public-runtime-admission.md) · [Ephemeral Queues](../ephemeral-queue.md)
- Capture inspection resolves Binary Fields against the original catalog. It needs the original Session pool context when the record contains pooled references. To exchange those values across Sessions, decode to owning text and intern it in the destination Session when encoding that Session's Binary layout. [Capture and inspection](../capture-inspection.md) · [Pool lifetime](../text-pools.md)
- The nested constraints test exports a retained record, compiles the text codec from the archive catalog, and round-trips its owning values through all four formats. Each result reproduces the original Binary payload. A valid JSON document with a mismatched nested pattern is rejected by the Field rule. The separate reclamation test verifies that surviving references still resolve after producer history is reclaimed. [Recorded readback test](../../test/test_field_constraints.cpp) · [Pool and reclamation tests](../../test/test_public_runtime_admission.cpp)

## Measure the supported paths

The final qualification pairs the fixed Binary and mixed-length byte workloads with same-host **0.8.7** controls. It also measures flat and compound Binary codec costs, pool operations, and compound text representations on macOS ARM64 and Linux ARM64. The [benchmark report](../../benchmarks/results/milestone-9-final-qualification/REPORT.md) gives the workload, verified message population, latency and throughput units, and the [retained evidence](../../benchmarks/results/milestone-9-final-qualification/ARCHIVE.md).
