# Schema-driven text serialization

`TextPayloadCodec` in `angaria/serialization.h` uses an exact fixed Binary schema to serialize and parse its owning `PayloadValue` values in JSON, XML, CSV or plain text. Compile it with `from_registry(registry, schema, limits)` or `from_snapshot(snapshot, schema, limits)`. The codec owns its resolved schema, so it can outlive the Registry. The application supplies the schema identity and chooses the format. [Runnable lesson 37](primer.md#37-serialize-the-same-values-in-four-text-formats)

Each representation lists Fields in schema order, including repeated occurrences. It carries active group rows. Each row and tuple keeps its member order, and arrays keep their declared length. An empty group is an empty list. Encoded text omits unused group slots and Binary pool ordinals. Symbol and UTF-8 String values travel as their exact text and decode to owning values. A text codec can work with those values before they are interned in a Session.

The codec applies the same value types, Field widths, numeric bounds, and text patterns as Binary. A parsed value can be handed to a Binary codec after its pooled text has been interned in that Binary codec's Session. The text serializer is an application interchange API. Native Queue schemas and portable message records retain their existing admission rules. [Binary values](message-payload.md) · [Field rules](field-operations.md) · [Pool lifetime](text-pools.md)

## Value representation

| Field | Shared value representation |
| --- | --- |
| Byte, signed and unsigned integers, Sequence | Exact decimal integer of the declared width. A plain `char` uses its unsigned octet value (0–255). |
| Boolean | `true` or `false`. |
| Float32, Float64 | Locale-independent decimal for finite values, including `-0`. Infinities and NaNs use a string `bits:0x` followed by 8 or 16 hex digits carrying the exact IEEE 754 bits. |
| Fixed ASCII, Symbol, UTF-8 String | JSON string grammar preserves exact bytes. Fixed ASCII retains its full width and any spaces. |
| Closed enumeration | A string containing the registered label. |
| Bit mask | A prefixed hexadecimal string with a digit for every four bits. |
| GUID | A lowercase hyphenated hexadecimal string in 8-4-4-4-12 groups. |
| Calendar date, year/month, year, month/day | Lists of decimal components `[year,month,day]`, `[year,month]`, `[year]` or `[month,day]`. |
| Time | `[nanosecondsSinceMidnight,offsetSeconds]`. UTC Fields require zero offset. |
| Date-time | `[year,month,day,nanosecondsSinceMidnight,offsetSeconds]`. |
| Timestamp | `[epochNanoseconds,offsetSeconds]` using the UTC epoch and the recorded display offset. |
| Duration | A signed decimal count in the Field's declared unit. |
| Array, tuple, repeating group | Lists. A repeating group is a list of its active row lists. |

The writer emits canonical lowercase bit masks and GUIDs. The reader also accepts uppercase hexadecimal digits and shorter or unprefixed bit masks that fit the Field.

Angaria reads integer tokens at their declared widths, including the complete `uint64_t` range. An intermediary that converts every JSON number to binary64 can lose precision on large integers. Preserve the decimal digits when forwarding these documents.

## Format framing

The same example message has an ASCII `Label` and a `Readings` array containing 4, 7 and 9.

**JSON** is a message array with one element per Field. The codec accepts JSON whitespace and the scalar and list forms described above. Its exact schema defines the message shape. [RFC 8259](https://www.rfc-editor.org/rfc/rfc8259.html)

~~~json
["A1",[4,7,9]]
~~~

**XML** uses one `<message>` root and `<array>` for each nested list. Scalar tags are `<string>`, `<number>` and `<boolean>`. Their contents are the corresponding JSON tokens with XML entity escaping. JSON string escapes carry characters such as NUL that XML 1.0 cannot represent literally. The parser accepts paired tags, structural XML whitespace, and predefined or valid numeric character references. Attributes, declarations, comments, CDATA, and DTDs are outside this vocabulary. [XML 1.0](https://www.w3.org/TR/xml/)

~~~xml
<message><string>&quot;A1&quot;</string><array><number>4</number><number>7</number><number>9</number></array></message>
~~~

**CSV** writes one record. Each cell holds one JSON value token so scalar strings and compound values are reversible. CSV quotes cells containing commas, quotes or record delimiters and doubles internal quote characters. The writer terminates the record with CRLF, which the reader treats as optional. An empty schema serializes to a bare CRLF. [RFC 4180 quoting](https://www.rfc-editor.org/rfc/rfc4180.html)

~~~csv
"""A1""","[4,7,9]"
~~~

**Plain text** uses one line per Field in schema order. Each line is the JSON-quoted Field name, an equals sign, one JSON value token and LF. Names are checked against the exact Field occurrence. An empty schema serializes to empty text.

~~~text
"Label"="A1"
"Readings"=[4,7,9]
~~~

## Limits and errors

`SerializationLimits::_maxTextBytes` defaults to 1 MiB and bounds the complete input or output, including escaping and framing. `_maxNodes` defaults to 65,536 and counts the message root, every list, and every scalar token, including calendar and time components. Plain-text names identify Fields separately from the value nodes. The parser limits nesting to 40 levels, which accommodates the schema's maximum compound depth with nested group rows.

Exceeding a text, node or nesting budget returns `CapacityExceeded`. Invalid syntax, incorrect shapes, unknown labels, and values that violate a Field rule return `InvalidArgument`. An absent schema returns `NotFound`. Binary and bounded byte profiles use their separate codecs. A text call returns one owning string or vector on success. An error returns without a partial value.
