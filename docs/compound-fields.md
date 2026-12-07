# Fixed Binary compound Fields

Step **9.3**, framework **0.9.3**, adds Fields that contain other Fields. A **fixed array** repeats one element definition a fixed number of times. A **tuple** contains a fixed sequence of members, each with its own definition. A **repeating group** contains a runtime number of rows up to a declared limit, and each row follows one tuple definition. These Fields can contain scalars or other compound Fields. [Scalar representations](scalar-formats.md) · [Runnable lesson](primer.md#34-combine-arrays-tuples-and-repeating-groups)

## Declare and use compound Fields

In TOML v5, declare child Fields before the compounds that name them. Each `[[fields]]` entry still has a `name` and a 32-bit `id`. The `[[messages]]` entry lists the names of the Fields at the outermost message level. [Complete TOML example](../examples/primer/compound-fields.toml)

| `type` | Additional TOML keys | Application value |
| --- | --- | --- |
| `"array"` | `element` names one Field and `count` is a positive integer. | `ArrayValue` with exactly `count` elements of the declared type. |
| `"tuple"` | `fields` is a nonempty, ordered list of Field names. | `TupleValue` with one value per member in that order. |
| `"repeating_group"` | `fields` is a nonempty, ordered list of row Field names and `max_rows` is positive. | `GroupValue` with zero through `max_rows` rows, each a `TupleValue`. |

Each C++ `FieldDescriptor` uses `BASE_BYTES`, the kind `Array`, `Tuple`, or `RepeatingGroup`, and the exact derived `_size`. Set `_logical._compoundFields` to the child Field IDs in order. Set `_logical._compoundCount` to the array length, zero for a tuple, or the group row limit. Register the child Fields before the parent. A Field may occur more than once in a member list. Registration preserves each occurrence and its position.

Compound references form an acyclic graph. A Field definition is immutable, and it can refer only to children that already have a registered definition. Codec compilation also resolves the complete graph from a caller-supplied snapshot and rejects cycles, missing children, or a representation that disagrees with its declared width. A path may have up to 16 compound layers. Width arithmetic must fit the 32-bit Field size, and the full message must fit the codec's payload budget. To change a member, member order, or bound, register a new Field identity and a new schema version.

For example, a row that carries an unsigned ID and a Boolean can be a `TupleValue{{std::uint8_t{1}, true}}`. Each array element and tuple member is a `PayloadElement` that owns one of the same alternatives as `PayloadValue`, including nested arrays, tuples, and groups. A `GroupValue` owns its active row tuples. The codec stores and returns one top-level `PayloadValue` per Field in the message definition. [Payload codec](message-payload.md) · [Primer source](../examples/primer/34_compound_fields.cpp)

## Wire layout and validation

The message remains fixed Binary. Child representations follow one another in declaration order at every level. They retain the widths and byte order of their own Field definitions.

| Field | Encoded size | Wire bytes |
| --- | --- | --- |
| Array | `count × element width` | The elements in order. |
| Tuple | Sum of member widths | The members in order. |
| Repeating group | `4 + max_rows × row width` | A little-endian unsigned 32-bit active row count, followed by the active rows and zero bytes for every inactive row slot. |

The fixed footprint lets a repeating group use the existing fixed-size Binary send, retry, capture, and replay paths. It reserves every row slot even in a message with zero active rows. For example, a group with three row slots and a four-byte row always occupies sixteen bytes. The first four bytes identify how many of the three slots hold values. Decoding returns only those active rows.

Encoding checks element and member counts, exact C++ value types, the group row limit, and each child's value constraints. Decoding and schema-driven validation reject excess row counts, nonzero bytes in inactive row slots, and invalid active values. An invalid `encode_into` call leaves the caller's output bytes unchanged. Direct delivery and recorded capture preserve the same Binary bytes. [Capture and inspection](capture-inspection.md)

An inspector uses the exact schema catalog and prints, for example, `array<3> = [20, 21, 22]`, `tuple = (1, true)`, and `group<max_rows=3> = [((1, true), 18), ((2, false), 19)]`. The empty group prints `[]`. Child Fields retain their scalar formatting inside compound values.

Step 9.3 introduced native Session format **5.11**. Use fresh Sessions with the current runtime. TOML version 5 adds the declarations and accepts the forms from earlier TOML versions. Existing scalar payload bytes and the portable record envelope retain their meanings. Recompile exhaustive `PayloadValue` visitors with cases for the three new alternatives. [Native format](mapped-format.md) · [Configuration](configuration.md#initial-fields-and-messages)
