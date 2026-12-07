# Symbols and UTF-8 string pools

Interning stores each distinct byte sequence once and gives it a stable reference. Every message using that text can then carry the reference in a fixed-width Binary Field. Each Session has separate pools for symbols and strings. A **symbol** is a short name such as an instrument code. Use a **UTF-8 string** for longer text such as a description. The text pools preserve the exact UTF-8 bytes. Empty text and embedded U+0000 are valid, and canonically equivalent spellings with different bytes get distinct references.

## Declare pooled Fields

Use TOML configuration version 6 or set the corresponding [logical Field descriptor](../include/angaria/descriptors.h) in C++. Each Field fits into an array, tuple, or repeating group wherever another fixed-width Field can occur.

| TOML type | C++ value | Per-Field bound | Binary width |
| --- | --- | --- | ---: |
| `symbol` | `SymbolValue` | `max_characters` from 1 to 64, default 64. Counts Unicode scalar values, the code points UTF-8 can encode. A base letter and a combining mark count separately. | 4 bytes |
| `string` | `Utf8StringValue` | `max_utf8_bytes` from 1 to 4,294,967,295, default 1,048,576. Counts encoded bytes. | 8 bytes |

In C++, use `FieldLogicalKind::Symbol` with `BASE_SYMBOL`, or `FieldLogicalKind::Utf8String` with `BASE_STRING`, and set `_textLimit` explicitly. A pooled Field requires a positive corresponding Session pool limit. The per-Field bound limits values that a message may reference. The Session pool limit governs how much distinct text may be interned across all Fields.

## Intern, encode, and read

1. Obtain a writable `TextPools` with `Session::text_pools()`. Call `intern_symbol` or `intern_string` and check the result. Repeating an exact value returns its committed reference, even after the pool fills.
2. Compile a `BinaryPayloadCodec` from the Registry, or from a snapshot with a handle for the snapshot's Session. Pass owning `SymbolValue` and `Utf8StringValue` values to `encode` or `encode_into`. Encoding looks up the text in the matching pool. Unknown text returns `NotFound`; an exceeded Field bound returns `InvalidArgument`. Failed encoding preserves the caller's output.
3. Send the fixed-width Binary payload. Admission verifies that the references are committed and fit their Fields. Native delivery, owning message copies, and native log replay retain the pool context. Decode yields owning strings, which can outlive the message or any Session handle.

The [complete primer program](../examples/primer/35_text_pools.cpp) exercises both Fields and queries usage. A pooled decoder can cap total copied text via `maxPooledTextBytes` on the Binary codec, an owning `Message`, or the portable record decoder. Repeated references each count toward the budget. For inspection, the same text budget bounds pooled materialization before escaping and then bounds rendered output. [Capture inspection](capture-inspection.md#inspection-limits)

## Capacity and lifetime

Set `[limits].symbols` to the number of distinct symbols, and `[limits].string_pool_bytes` to the string record byte budget. In C++ set `_symbols` and `_stringPoolBytes` on `SessionOptions::_limits`. A zero capacity disables its pool. The string pool charges each distinct value `8 + round_up(utf8_bytes, 8)` bytes, including eight bytes for the empty string. Check `TextPools::usage()` for the committed symbol count, string count, charged string bytes and the two limits. An exhausted pool returns `CapacityExceeded` for new text. Interning is independent of Queue credit, producer log space and the catalog seal. An interned value consumes capacity even if a later send is rejected.

Committed references remain valid until the whole Session is retired. Delivery, acknowledgment, producer reclamation, and Task replacement leave pool entries in place. Ephemeral Queues still have no backing file for their payloads or progress. A pooled schema used on such a Queue draws from the same Session text storage. Plan pool capacity for the number of distinct values expected over a Session's lifetime.

Symbols and strings use separate namespaces of one-based ordinals. C++ reference values include the Session identity. The fixed Binary bytes contain only the little-endian ordinal, and the enclosing message supplies the Session. A fresh pooled send rejects a view with known foreign Session provenance. Prepared raw bytes use the destination Session’s namespace. A portable capture needs the original schema catalog and matching text pools to decode these references. `LogArchive::text_pools()` provides read-only access when the captured catalog uses pooled Fields. Its producer archive byte budget covers producer records and extents; pool capacity and decoder materialization are separate limits. To move a value to another Session, decode its text, intern it in the target Session, and encode with that Session's codec.

## Native layout

Starting with Session format 5.12, Session creation makes `text-pools.ang` in the unpublished Session directory if either pool is enabled. The file has a 4,096-byte header followed by `264 × symbols` bytes of symbol slots and `string_pool_bytes` bytes of string record space. The header uses the `ANGPOOL1` magic, a u64 version of 1 at byte 8, Session identity halves at 16 and 24, a u32 symbol limit at 32, and a u64 string byte limit at 40. Native u64 committed controls at offsets 64 and 128 record the symbol count and string byte tail. Other header bytes are zero.

Each symbol slot has a u32 byte length, a u32 scalar count, and up to 256 UTF-8 bytes with zero padding. Each string record has a u64 byte length and zero padding to an eight-byte boundary. A writer commits the bytes before advancing the relevant control with release ordering. Writers coordinate through the pool file's native lock. Readers acquire the committed controls and lazily index new immutable entries. A process interrupted before publishing a control leaves its proposed entry outside the committed prefix. This follows the local-filesystem, running-host recovery contract. [Native format](mapped-format.md)
