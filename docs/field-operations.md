# Field operations

## Bit masks

A bit mask is a fixed-width value whose individual bits can represent switches or membership. The public [payload types](../include/angaria/payload.h) support masks with 8, 16, 32, 64, 128, or 256 bits. Bit 0 is the least significant bit. For wide values, `_bytes[0]` contains bits 0 through 7, in the existing [Binary layout](scalar-formats.md#binary-representations).

Use `BitFieldValue` for a Field of up to 64 bits. Supply the Field's declared width in bits to each operation. For example, `value.test(7, 16)` tests bit 7 of a 16-bit Field. The operation checks that each operand fits the supplied width. `BitField128Value` and `BitField256Value` carry their width in the type. Their operations take operands of that same type.

| Operation | Behavior |
| --- | --- |
| `test`, `set` | Read one bit or set it to the requested state. `set` defaults to `true`. An out-of-range index returns `InvalidArgument` and leaves the mask untouched. |
| `bit_and`, `bit_or`, `bit_xor` | Combine the corresponding bits of two masks and return a new value. |
| `bit_not` | Invert every bit within the Field width and return a new value. |
| `shift_left`, `shift_right` | Move bits by the requested count, fill vacated positions with zeros, and discard bits that leave the width. A shift of at least the width produces a zero mask. |
| `from_hex`, `to_hex` | Read or render a hexadecimal magnitude with the most significant digit first. `from_hex` accepts upper- or lowercase digits, an optional `0x` or `0X` prefix, and one to `width / 4` digits. It rejects signs, separators, whitespace, and excess digits. `to_hex` emits `0x` followed by exactly `width / 4` lowercase digits. For a 16-bit Field, input `A` renders as `0x000a`. |

The narrow example `value.set(7, 16, false)` clears bit 7. The wide equivalent is `wide.set(7, false)`. Every operation returns a `Result` or `OperationResult`. Check the result before using it. Operations work on process-local values and use the same widths and payload alternatives as Binary encoding and decoding.

## Field constraints and units

Use TOML configuration version 7 to declare `minimum`, `maximum`, `pattern`, or `units` on a Field. In C++, set the matching members of `FieldDescriptor::_constraints`. Angaria retains this metadata with the exact Field definition. Encoding, decoding, and native admission check each value, including values inside arrays, tuples, and active repeating-group rows. A failed `encode_into` call leaves the caller's buffer intact. [TOML reference](configuration.md) · [Runnable lesson](primer.md#36-check-field-values-against-a-schema)

### Numeric bounds

`minimum` and `maximum` are inclusive and independently optional. If both are present, `minimum` must be at most `maximum`. Bounds apply to ordinary integer and floating-point Fields, signed Duration counts in the Field's declared duration unit, and unsigned Sequence values. In C++, supply the corresponding `std::int64_t`, `std::uint64_t`, or `double` alternative of `FieldBound`. In TOML, use a floating-point literal such as `1.0` for a floating-point bound. An integer bound accepts a TOML integer or a decimal string, which can express an unsigned value above the TOML integer limit.

Floating-point endpoints must be finite. A float32 endpoint rounds to the Field's float32 representation and then promotes for comparison. A bounded Field rejects `NaN`, which has no numeric ordering. It rejects positive infinity when a maximum is present and negative infinity when a minimum is present.

### Text patterns

`pattern` applies to Fixed ASCII, Symbol, and UTF-8 String Fields. It is a regular expression, a rule that describes a set of text values. Angaria uses RE2 in UTF-8 mode and matches the entire value. A pattern such as `[A-Z]{4}` accepts exactly four ASCII capital letters. Groups, character classes, and repetition counts are available. Lookaround and backreferences are unsupported. A pattern allows at most 1,024 UTF-8 bytes and has a 1 MiB regex representation budget.

For Fixed ASCII, the pattern sees all declared bytes, including padding bytes supplied by the caller. For a Symbol or UTF-8 String, it sees the exact stored text. The match uses the original bytes without trimming or Unicode normalization. The Field's width and text limits still apply. [RE2 syntax](https://github.com/google/re2/wiki/Syntax) · [Fixed ASCII and Binary values](message-payload.md) · [Pooled text](text-pools.md)

### Unit labels

`units` is a nonempty UTF-8 label such as `ticks`. It documents what a value measures. The label causes no conversion and adds no bytes to the Binary payload. For Duration Fields, the separate duration `unit` still selects the interpretation of the signed count. [Duration representation](scalar-formats.md#binary-representations)
