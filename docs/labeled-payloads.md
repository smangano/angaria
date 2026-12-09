# FIX TagValue and SBE payload labels

Step **9.1**, framework **0.9.1**, adds two format labels for application-encoded bounded bytes. The application supplies a complete FIX TagValue or Simple Binary Encoding (SBE) byte span and interprets it using its own protocol library or schema. [FIX TagValue standard](https://fixtrading.org/packages/fix-tagvalue-encoding/) · [SBE standard](https://fixtrading.org/standards/simple-binary-encoding-sbe/)

## Register and send

| Payload format | C++ value | TOML `payload_format` | Record code |
| --- | --- | --- | ---: |
| Generic bounded bytes | `PayloadFormat::OpaqueBytes` | `"opaque_bytes"` | 6 |
| FIX TagValue | `PayloadFormat::FixTagValue` | `"fix_tag_value"` | 7 |
| Simple Binary Encoding | `PayloadFormat::Sbe` | `"sbe"` | 8 |

Use `MessageDescriptor::_payloadProfile = PayloadProfile::BoundedBytes`, set `_payloadFormat` to the expected label, and set a positive `_maxPayloadBytes`. Read the effective format with `payload_format()`. TOML uses `payload_profile = "bounded_bytes"`, `payload_format`, and `max_payload_bytes` on each `[[messages]]` declaration. Leaving the format unset selects `OpaqueBytes` for bounded schemas or `Binary` for fixed schemas.

A publication header supplies the exact `SchemaId`, the schema's format label, and a byte count equal to the payload span's length. A fresh wrong label returns `UnsupportedPolicy`. A fresh oversize frame returns `PayloadTooLarge`. Register another schema version to change the label or maximum. Once a publication ID has been accepted, retry compares the original label, length, and bytes, and a difference returns `Conflict`. The configured maximum checks size. Applications handle FIX tags and session behavior and select the SBE schema, template, and version. [Bounded byte admission and retry](bounded-byte-payloads.md) · [Runnable lesson](primer.md#32-carry-fix-tagvalue-and-sbe-bytes)

## Receive and replay

Recorded direct sends and Publishing preserve the label, exact bytes, and length through receive, owning copies, capture export, and replay. Dedicated ephemeral Queues preserve them through live delivery within their generation. The inspector displays the format and byte count using the exact Session schema. Typed Binary decode is reserved for `Binary`. [Capture and inspection](capture-inspection.md) · [Ephemeral Queue](ephemeral-queue.md)

Use fresh [native Session files](mapped-format.md). The bounded Schema body stores the label in the word at offset 80. A zero word represents the default `OpaqueBytes`. Words 7 and 8 represent the new labels. Fixed Binary schemas use this word for their Field count. The producer and portable records use their existing format field and actual byte count. Readers that lack a new code reject it. [Native format](mapped-format.md) · [Portable records](message-record.md)

The Step 9.1 matched workload measures delivery under all three bounded labels with the same byte sequence. [macOS ARM64 and Linux ARM64 results](../benchmarks/results/milestone-9-payload-labels/REPORT.md)
