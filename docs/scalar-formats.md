# Extended Binary scalar formats

Step **9.2**, framework **0.9.2**, adds wide bit fields, date and time values, durations, sequence numbers, and GUIDs. A **scalar** is one value at one position in a message schema. Each Field here uses a fixed byte width and fits into the same packed Binary layout as ordinary integers. [Binary payload contract](message-payload.md) · [Runnable lesson](primer.md#33-encode-dates-times-and-other-fixed-width-scalars)

## Declare Fields in TOML

Use `config_version = 4` to declare these Fields with cpptoml. Versions 1 through 3 retain their existing syntax. Version 4 also accepts earlier Field forms and version 3 payload profiles. The entry in `[[fields]]` still supplies a unique `name` and `id`. Message definitions reference that name in their ordered `fields` list.

| Field `type` | Additional keys | C++ value |
| --- | --- | --- |
| `"bits"` | `bits` is 8, 16, 32, 64, 128, or 256. | `BitFieldValue` through 64 bits, `BitField128Value` at 128 bits, `BitField256Value` at 256 bits. |
| `"date"` | `shape` is `"calendar_date"` (default), `"year_month"`, `"year"`, or `"month_day"`. | `DateValue` holding the corresponding C++ chrono value. |
| `"time"` | `notation` is `"twenty_four_hour"` (default) or `"twelve_hour"`. Optional `zone` as below. | `TimeValue` with nanoseconds since midnight and seconds of UTC offset. |
| `"date_time"` | Optional `zone`. | `DateTimeValue` with a full calendar date and a time of day. |
| `"timestamp"` | Optional `zone`. | `TimestampValue` with a UTC instant and seconds of UTC offset. |
| `"duration"` | Required `unit`. | `DurationValue` with a signed count and the declared `DurationUnit`. |
| `"sequence"` | None. | `SequenceValue` wrapping an unsigned 64-bit number. |
| `"guid"` | None. | `GuidValue` wrapping an array of 16 bytes. |

The zone choices for time, date-time, and timestamp are `"utc"` (default) and `"recorded_offset"`. An **offset** is the number of seconds by which local time differs from UTC. A clock in UTC uses an offset of zero. A recorded offset is local time minus UTC. It preserves a numeric displacement, which can include seconds. The application determines the offset for a particular location and instant.

Duration units are `"years"`, `"months"`, `"days"`, `"hours"`, `"minutes"`, `"seconds"`, `"milliseconds"`, `"microseconds"`, and `"nanoseconds"`. Each Field has one fixed unit. The application chooses how to interpret calendar units or convert between units.

## Binary representations

A Field's logical kind and parameters determine its width and meaning. C++ callers declare the corresponding `FieldLogicalKind` and any applicable `_dateShape`, `_clockNotation`, or `_zone` in `FieldDescriptor::_logical`. The value must use the exact schema alternative. Multi-byte integers are little-endian and signed integers use two's complement.

| Logical kind | Storage base | Width | Payload bytes and bounds |
| --- | --- | ---: | --- |
| Bits, 128 or 256 | `BASE_BYTES` | 16 or 32 | The array begins with bits 0 through 7, bit 0 in the least significant bit of the first byte. Every bit pattern is valid. Smaller masks keep their prior encodings. |
| Date, calendar date | `BASE_DATE` | 4 | Signed 16-bit year, one unsigned byte for month, one for day. |
| Date, year-month | `BASE_DATE` | 3 | Signed 16-bit year followed by one unsigned month byte. |
| Date, year | `BASE_DATE` | 2 | Signed 16-bit year. |
| Date, month-day | `BASE_DATE` | 2 | One unsigned month byte followed by one unsigned day byte. February 29 is allowed for this yearless shape. |
| Time | `BASE_TIME` | 8 or 12 | Signed 64-bit nanoseconds since midnight in the selected local clock or UTC. Optional signed 32-bit offset seconds follow it. |
| Date-time | `BASE_DATE` | 12 or 16 | Calendar date followed by the time representation. |
| Timestamp | `BASE_TIMESTAMP` | 8 or 12 | Signed 64-bit nanoseconds since 1970-01-01T00:00:00Z. Optional signed 32-bit offset seconds follow it. |
| Duration | The corresponding unit base, for example `BASE_MICROSECS` | 8 | Signed 64-bit count in the declared unit. |
| Sequence | `BASE_UINT64` | 8 | Unsigned 64-bit application value. The sending application chooses the numbering and any rules about gaps or wrap. |
| GUID | `BASE_BYTES` | 16 | Bytes in array order, matching the octet order used by standard UUID text. Every 16-byte value is accepted. [RFC 9562 §4](https://www.rfc-editor.org/rfc/rfc9562.html#section-4) |

Calendar shapes use the Gregorian calendar as implemented by C++ chrono, extended to all representable years. Year values run from −32767 through +32767, including zero. Calendar dates follow leap-year and month-length rules. Time of day spans the half-open range `[0, 86400)` seconds from midnight and uses a uniform 86,400-second day. A twelve-hour display uses the same nanosecond count as a twenty-four-hour display. It changes how inspection presents the time. UTC Fields require a zero offset in the C++ value and store the time or instant alone. Recorded offsets must be strictly between −86,400 and +86,400 seconds. A timestamp's optional offset adds local clock context to its UTC instant.

The application sets the sequence Field independently of the Queue sequence and publication ID that Angaria assigns. A **GUID** (globally unique identifier) uses an opaque 16-byte identifier here. Producers can apply their own generation, version, and variant rules. The inspector prints the bytes as lowercase hexadecimal in the 8-4-4-4-12 grouping.

## Admission, inspection, and compatibility

Encoding rejects an incorrect value alternative, a date shape or duration unit that differs from the schema, and out-of-range calendar, time, or offset values. Decoding and native Binary admission validate the corresponding wire constraints before exposing a value or accepting a publication. Every bit pattern is meaningful for the fixed-width counters and GUIDs. Direct delivery, recorded replay, and capture retain the exact Binary bytes; decode with the matching Session and schema catalog.

Inspection uses the logical shape, notation, zone, and unit from that catalog. For example, it prints an offset twelve-hour time as `01:00:00.000000005 PM +01:01:01`, a UTC date-time as `2024-02-29T00:01:00.000000000Z`, and a duration count with its declared unit in the type label. A timestamp displays its signed UTC nanosecond count directly so its full range is available without calendar conversion. [Capture and inspection](capture-inspection.md)

A Field's representation is immutable once registered. Choose a new Field identity and schema version to change a mask width, calendar shape, time notation or zone, duration unit, or other representation. The [native Session format](mapped-format.md) identifies the current format. Create fresh development Sessions when moving from earlier native formats. Source code with an exhaustive `PayloadValue` visitor needs cases for the added alternatives.
