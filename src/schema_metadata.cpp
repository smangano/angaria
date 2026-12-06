#include "schema_metadata.h"

#include "angaria/detail/byte_operations.h"
#include "angaria/detail/checked_arithmetic.h"
#include "angaria/detail/error_support.h"
#include "angaria/detail/field_representation.h"
#include "angaria/detail/identity_helpers.h"
#include "angaria/detail/wire_codes.h"

#include "compound_fields.h"
#include "definition_metadata.h"
#include "field_constraints.h"
#include "producer_log_format.h"
#include "runtime_state.h"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <limits>
#include <new>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace angaria::detail::mapped
{
  namespace
  {
    namespace wire = angaria::detail::wire;

    using definition::check_registration;
    using definition::body_begin;
    using definition::host_size;
    using definition::encode_text;
    using definition::decode_text;

    using angaria::detail::CodecFailure;
    using angaria::detail::IntegerShape;
    using angaria::detail::integer_shape;
    using angaria::detail::valid_field_id;
    using angaria::detail::all_zero;
    using angaria::detail::codec_fail;
    using angaria::detail::codec_require;
    using angaria::detail::value_or_throw;
    using angaria::detail::read_unsigned_le;
    using angaria::detail::signed_from_bits;
    using angaria::detail::write_unsigned_le;

    constexpr std::size_t fixed_bytes = 88;
    constexpr std::uint16_t logical_attributes = 1;
    constexpr std::uint16_t constraint_attributes = 2;
    constexpr std::uint16_t minimum_present = 1;
    constexpr std::uint16_t maximum_present = 2;
    constexpr std::uint16_t pattern_present = 4;
    constexpr std::uint16_t units_present = 8;

    std::uint16_t base_code(EFieldBase base, ErrorCode code)
    {
      const auto encoded = wire::encode(base, wire::field_bases, 0);
      codec_require(encoded.has_value(), code, "field.base", "Unknown Field base type");
      return *encoded;
    }

    EFieldBase decode_base(std::uint16_t code)
    {
      const auto decoded = wire::decode(code, wire::field_bases, 0);
      codec_require(decoded.has_value(), ErrorCode::IoError, "field.base", "Unknown stored Field base code");
      return *decoded;
    }

    void check_number(const EnumerationNumber& number, IntegerShape shape, ErrorCode code,
                       std::string_view path)
    {
      if (shape._signed)
      {
        const auto* value = std::get_if<std::int64_t>(&number);
        codec_require(value != nullptr, code, path, "Enumerator value must match the signed storage base");
        const auto minimum = shape._bytes == 8 ? std::numeric_limits<std::int64_t>::min() :
            -(std::int64_t{1} << (shape._bytes * 8 - 1));
        const auto maximum = shape._bytes == 8 ? std::numeric_limits<std::int64_t>::max() :
            (std::int64_t{1} << (shape._bytes * 8 - 1)) - 1;
        codec_require(*value >= minimum && *value <= maximum, code, path,
                "Enumerator value exceeds the signed storage width");
      }
      else
      {
        const auto* value = std::get_if<std::uint64_t>(&number);
        codec_require(value != nullptr, code, path, "Enumerator value must match the unsigned storage base");
        const auto maximum = shape._bytes == 8 ? std::numeric_limits<std::uint64_t>::max() :
            (std::uint64_t{1} << (shape._bytes * 8)) - 1;
        codec_require(*value <= maximum, code, path, "Enumerator value exceeds the unsigned storage width");
      }
    }

    std::uint16_t logical_code(FieldLogicalKind kind, ErrorCode code)
    {
      const auto encoded = wire::encode(kind, wire::logical_kinds, 0);
      codec_require(encoded.has_value(), code, "field.logical.kind", "Unknown logical Field kind");
      return *encoded;
    }

    bool has_zone(FieldLogicalKind kind)
    {
      return kind == FieldLogicalKind::Time || kind == FieldLogicalKind::DateTime ||
             kind == FieldLogicalKind::Timestamp;
    }

    void check_temporal_settings(const FieldLogicalMetadata& logical, ErrorCode code)
    {
      if (logical._dateShape != DateShape::CalendarDate)
      {
        codec_require(logical._kind == FieldLogicalKind::Date && wire::encode(logical._dateShape, wire::date_shapes, 0),
                code, "field.shape", "Only a Date Field accepts a valid alternate date shape");
      }
      if (logical._clockNotation != ClockNotation::TwentyFourHour)
      {
        codec_require(logical._kind == FieldLogicalKind::Time && wire::encode(logical._clockNotation, wire::clock_notations, 0),
                code, "field.notation", "Only a Time Field accepts a valid alternate clock notation");
      }
      if (logical._zone != ZoneRepresentation::Utc)
      {
        codec_require(has_zone(logical._kind) && wire::encode(logical._zone, wire::zone_representations, 0),
                code, "field.zone", "Only Time, DateTime, and Timestamp Fields accept a recorded offset");
      }
    }

    void check_compound_shape(FieldLogicalKind kind, std::uint32_t count, std::uint64_t members,
                              ErrorCode code)
    {
      codec_require(members > 0 && members <= std::numeric_limits<std::uint32_t>::max(),
              code, "field.compound_fields", "A compound Field requires an encodable, nonempty list of child Fields");
      if (kind == FieldLogicalKind::Array)
      {
        codec_require(members == 1, code, "field.compound_fields", "An array requires exactly one element Field");
      }
      const bool tuple = kind == FieldLogicalKind::Tuple;
      codec_require((count == 0) == tuple, code, "field.compound_count",
              "Tuple count must be zero and array and group counts must be positive");
    }

    void check_text_limit(const FieldLogicalMetadata& logical, ErrorCode code)
    {
      switch (logical._kind)
      {
      case FieldLogicalKind::Symbol:
        codec_require(logical._textLimit != 0 && logical._textLimit <= max_symbol_characters, code,
                "field.max_characters", "A Symbol Field requires a limit of one through 64 Unicode scalar values");
        return;
      case FieldLogicalKind::Utf8String:
        codec_require(logical._textLimit != 0, code, "field.max_utf8_bytes", "A UTF-8 string Field requires a positive byte limit");
        return;
      default:
        codec_require(logical._textLimit == 0, code, "field.text_limit", "Only pooled Fields can declare a text limit");
      }
    }

    void check_logical(const FieldDescriptor& descriptor, ErrorCode code)
    {
      const auto& logical = descriptor._logical;
      static_cast<void>(logical_code(logical._kind, code));
      check_temporal_settings(logical, code);
      check_text_limit(logical, code);
      if (logical._kind != FieldLogicalKind::Enumeration)
      {
        codec_require(logical._enumerators.empty(), code, "field.enumerators",
                "Only an enumeration Field can contain enumerator entries");
      }
      if (!compound_kind(logical._kind))
      {
        codec_require(logical._compoundFields.empty() && logical._compoundCount == 0, code,
                "field.compound_fields", "Only compound Fields can declare child Fields or a repeat count");
      }
      switch (logical._kind)
      {
      case FieldLogicalKind::None:
        if (descriptor._base == EFieldBase::BASE_INT8)
        {
          codec_require(descriptor._size == 1, code, "field.size", "An int8 Field occupies exactly one byte");
        }
        return;
      case FieldLogicalKind::Boolean:
        codec_require(descriptor._base == EFieldBase::BASE_BYTE && descriptor._size == 1,
                code, "field.logical", "A Boolean requires byte storage and size one");
        return;
      case FieldLogicalKind::Bits:
      {
        const auto shape = integer_shape(descriptor._base);
        codec_require((shape && !shape->_signed && descriptor._size == shape->_bytes) ||
                advanced_field_width(descriptor), code, "field.logical",
                "A bit Field requires exact unsigned 8/16/32/64-bit storage or 16/32 bytes");
        return;
      }
      case FieldLogicalKind::Date:
      case FieldLogicalKind::Time:
      case FieldLogicalKind::DateTime:
      case FieldLogicalKind::Timestamp:
      case FieldLogicalKind::Duration:
      case FieldLogicalKind::Sequence:
      case FieldLogicalKind::Guid:
      case FieldLogicalKind::Symbol:
      case FieldLogicalKind::Utf8String:
      {
        const auto width = advanced_field_width(descriptor);
        codec_require(width.has_value(), code, "field.base", "Logical Field requires its defined storage base");
        codec_require(descriptor._size == *width, code, "field.size", "Logical Field requires its exact wire width");
        return;
      }
      case FieldLogicalKind::FixedAscii:
        codec_require(descriptor._base == EFieldBase::BASE_CHARS && descriptor._size != 0,
                code, "field.logical", "A fixed ASCII Field requires chars storage and a positive byte size");
        return;
      case FieldLogicalKind::Array:
      case FieldLogicalKind::Tuple:
      case FieldLogicalKind::RepeatingGroup:
        codec_require(descriptor._base == EFieldBase::BASE_BYTES && descriptor._size != 0, code,
                "field.logical", "A compound Field requires byte storage and a positive wire width");
        check_compound_shape(logical._kind, logical._compoundCount, logical._compoundFields.size(), code);
        for (const auto child : logical._compoundFields)
        {
          codec_require(valid_field_id(child) && child != descriptor._id, code, "field.compound_fields",
                  "A compound Field requires valid child IDs distinct from its own identity");
        }
        return;
      case FieldLogicalKind::Enumeration:
        break;
      }
      const auto shape = integer_shape(descriptor._base);
      codec_require(shape && descriptor._size == shape->_bytes, code, "field.logical",
              "An enumeration requires integer storage of the exact width");
      codec_require(!logical._enumerators.empty(), code, "field.enumerators", "An enumeration requires at least one entry");
      std::set<std::string_view> names;
      std::set<EnumerationNumber> numbers;
      for (std::size_t index = 0; index < logical._enumerators.size(); ++index)
      {
        const auto& entry = logical._enumerators[index];
        const auto path = "field.enumerators[" + std::to_string(index) + "]";
        const auto namePath = path + ".name";
        value_or_throw<CodecFailure>(validate_metadata_text(entry._name, true, true, namePath.c_str(), code));
        check_number(entry._value, *shape, code, path + ".value");
        codec_require(names.insert(entry._name).second, code, namePath, "Enumerator labels must be unique");
        codec_require(numbers.insert(entry._value).second, code, path + ".value", "Enumerator numeric values must be unique");
      }
    }

    FieldBound normalized_bound(const FieldDescriptor& descriptor, const FieldBound& bound,
                                ErrorCode code, std::string_view path)
    {
      if (const auto shape = integer_bound_shape(descriptor))
      {
        if (shape->_signed)
        {
          const auto* value = std::get_if<std::int64_t>(&bound);
          const auto maximum = shape->_bytes == 8 ? std::numeric_limits<std::int64_t>::max() :
              (std::int64_t{1} << (shape->_bytes * 8 - 1)) - 1;
          codec_require(value && *value >= -maximum - 1 && *value <= maximum, code, path,
                        "Bound must be a signed integer within the Field's width");
        }
        else
        {
          const auto* value = std::get_if<std::uint64_t>(&bound);
          const auto maximum = shape->_bytes == 8 ? std::numeric_limits<std::uint64_t>::max() :
              (std::uint64_t{1} << (shape->_bytes * 8)) - 1;
          codec_require(value && *value <= maximum, code, path,
                        "Bound must be an unsigned integer within the Field's width");
        }
        return bound;
      }
      codec_require(floating_bound(descriptor), code, path, "Only supported numeric Fields allow a bound");
      const auto* value = std::get_if<double>(&bound);
      codec_require(value && std::isfinite(*value), code, path, "Bound must be a finite floating-point value");
      if (descriptor._base == EFieldBase::BASE_FLOAT32)
      {
        codec_require(std::abs(*value) <= std::numeric_limits<float>::max(), code, path,
                      "Bound must fit the finite float32 range");
      }
      return canonical_field_bound(descriptor, bound);
    }

    void check_constraints(const FieldDescriptor& descriptor, ErrorCode code)
    {
      const auto& constraints = descriptor._constraints;
      std::optional<FieldBound> minimum;
      if (constraints._minimum)
      {
        minimum = normalized_bound(descriptor, *constraints._minimum, code, "field.minimum");
      }
      if (constraints._maximum)
      {
        const auto maximum = normalized_bound(descriptor, *constraints._maximum, code, "field.maximum");
        codec_require(!minimum || *minimum <= maximum, code, "field.maximum",
                      "Maximum must be at least the minimum in the Field's storage representation");
      }
      if (constraints._pattern)
      {
        const auto kind = descriptor._logical._kind;
        codec_require(kind == FieldLogicalKind::FixedAscii || pool_field_kind(kind), code, "field.pattern",
                      "Only FixedAscii, Symbol, and Utf8String Fields allow a pattern");
        const auto& pattern = *constraints._pattern;
        value_or_throw<CodecFailure>(validate_metadata_text(pattern, false, true, "field.pattern", code));
        try
        {
          validate_field_pattern(pattern, code);
        }
        catch (const RuntimeFailure& failure)
        {
          throw CodecFailure{failure._error};
        }
      }
      if (constraints._units)
      {
        const auto& units = *constraints._units;
        codec_require(units.size() <= std::numeric_limits<std::uint32_t>::max(), code, "field.units",
                      "Units text is too long for the Field definition");
        value_or_throw<CodecFailure>(validate_metadata_text(units, true, true, "field.units", code));
      }
    }

    void check_field(const FieldDescriptor& descriptor, ErrorCode code)
    {
      codec_require(valid_field_id(static_cast<std::uint32_t>(descriptor._id)), code, "field.id",
              "Field identity must have the 0xEE high byte");
      value_or_throw<CodecFailure>(validate_metadata_text(descriptor._name, true, true, "field.name", code));
      value_or_throw<CodecFailure>(validate_metadata_text(descriptor._doc, false, false, "field.doc", code));
      static_cast<void>(base_code(descriptor._base, code));
      check_logical(descriptor, code);
      if (!descriptor._constraints.empty())
      {
        check_constraints(descriptor, code);
      }
    }

    std::uint64_t checked_sum(std::uint64_t left, std::uint64_t right, ErrorCode code)
    {
      const auto result = checked_add(left, right);
      codec_require(result && *result <= max_log_bytes, code, "field.definition", "Field definition length overflows");
      return *result;
    }

    std::uint64_t logical_attributes_bytes(const FieldDescriptor& descriptor, ErrorCode code)
    {
      if (descriptor._logical._kind == FieldLogicalKind::None)
      {
        return 0;
      }
      if (compound_kind(descriptor._logical._kind))
      {
        // The validated member count fits u32.
        return 16 + std::uint64_t{descriptor._logical._compoundFields.size()} * 4;
      }
      if (pool_field_kind(descriptor._logical._kind))
      {
        return 16;
      }
      if (descriptor._logical._kind != FieldLogicalKind::Enumeration)
      {
        return 8;
      }
      const auto entryBytes = checked_multiply(descriptor._logical._enumerators.size(), 24);
      codec_require(entryBytes.has_value(), code, "field.enumerators", "Enumerator entry array length overflows");
      auto bytes = checked_sum(16, *entryBytes, code);
      for (const auto& entry : descriptor._logical._enumerators)
      {
        bytes = checked_sum(bytes, entry._name.size(), code);
      }
      return bytes;
    }

    std::uint64_t attributes_bytes(const FieldDescriptor& descriptor, ErrorCode code)
    {
      auto bytes = logical_attributes_bytes(descriptor, code);
      const auto& constraints = descriptor._constraints;
      if (!constraints.empty())
      {
        bytes = checked_sum(bytes, field_constraint_footer_bytes, code);
        if (constraints._pattern)
        {
          bytes = checked_sum(bytes, constraints._pattern->size(), code);
        }
        if (constraints._units)
        {
          bytes = checked_sum(bytes, constraints._units->size(), code);
        }
      }
      return bytes;
    }

    std::uint64_t field_body_bytes(const FieldDescriptor& descriptor, ErrorCode code)
    {
      auto bytes = checked_sum(fixed_bytes, attributes_bytes(descriptor, code), code);
      bytes = checked_sum(bytes, descriptor._name.size(), code);
      return checked_sum(bytes, descriptor._doc.size(), code);
    }

    void check_bounded_maximum(std::uint64_t maximum, ErrorCode code)
    {
      const auto unaligned = checked_add(recorded::publication_fixed_bytes + recorded::destination_bytes, maximum);
      const auto recordBytes = unaligned ? checked_align(*unaligned, recorded::publication_alignment) : std::nullopt;
      const auto end = recordBytes ? checked_add(recorded::producer_header_bytes, *recordBytes) : std::nullopt;
      codec_require(maximum > 0 && end && *end <= max_log_bytes && fits_host_size(*end), code,
              "message.max_payload_bytes",
              "Bounded-byte maximum must be positive and fit a one-destination record within the native producer limit");
    }

    void check_schema(const MessageDescriptor& descriptor, ErrorCode code)
    {
      codec_require(descriptor._schema._type != MessageType::Invalid && descriptor._schema._version != 0,
              code, "message.schema", "Message type and schema version must be nonzero");
      value_or_throw<CodecFailure>(validate_metadata_text(descriptor._name, true, true, "message.name", code));
      value_or_throw<CodecFailure>(validate_metadata_text(descriptor._doc, false, false, "message.doc", code));
      switch (descriptor._payloadProfile)
      {
      case PayloadProfile::FixedBinary:
        codec_require(descriptor.payload_format() == PayloadFormat::Binary, code, "message.payload_format",
                "Fixed Binary schemas require the Binary payload format");
        codec_require(!descriptor._maxPayloadBytes, code, "message.max_payload_bytes",
                "Fixed Binary schemas have no configured payload maximum");
        break;
      case PayloadProfile::BoundedBytes:
        codec_require(wire::is_bounded_payload_format(descriptor.payload_format()), code, "message.payload_format",
                "Bounded-byte schemas require OpaqueBytes, FIX TagValue, or SBE");
        codec_require(descriptor._fields.empty(), code, "message.fields",
                "Bounded-byte schemas cannot declare Fields");
        check_bounded_maximum(descriptor._maxPayloadBytes.value_or(0), code);
        break;
      default:
        codec_fail(code, "message.payload_profile", "Unknown schema payload profile");
      }
      for (const auto id : descriptor._fields)
      {
        codec_require(valid_field_id(static_cast<std::uint32_t>(id)), code, "message.fields",
                "Schema Field identities must retain the 0xEE high byte");
      }
    }

    std::uint64_t number_bits(const EnumerationNumber& number)
    {
      return std::visit([](auto value)
      {
        return static_cast<std::uint64_t>(value);
      }, number);
    }

    EnumerationNumber decode_number(std::uint64_t bits, IntegerShape shape, ErrorCode code,
                                      std::string_view path)
    {
      EnumerationNumber number;
      if (shape._signed)
      {
        const auto value = signed_from_bits<std::int64_t>(bits);
        number = value;
      }
      else
      {
        number = bits;
      }
      check_number(number, shape, code, path);
      return number;
    }

    void write_logical_attributes(std::span<std::byte> bytes, const FieldDescriptor& descriptor,
                                    std::uint64_t begin)
    {
      write_unsigned_le<std::uint16_t>(bytes, fixed_bytes, 1);
      write_unsigned_le<std::uint16_t>(bytes, fixed_bytes + 2,
          logical_code(descriptor._logical._kind, ErrorCode::InvalidArgument));
      const auto& logical = descriptor._logical;
      if (logical._kind == FieldLogicalKind::Date)
      {
        bytes[fixed_bytes + 4] = static_cast<std::byte>(*wire::encode(logical._dateShape, wire::date_shapes, 0));
      }
      if (logical._kind == FieldLogicalKind::Time)
      {
        bytes[fixed_bytes + 5] = static_cast<std::byte>(*wire::encode(logical._clockNotation, wire::clock_notations, 0));
      }
      if (has_zone(logical._kind))
      {
        bytes[fixed_bytes + 6] = static_cast<std::byte>(*wire::encode(logical._zone, wire::zone_representations, 0));
      }
      if (compound_kind(logical._kind))
      {
        write_unsigned_le<std::uint32_t>(bytes, fixed_bytes + 8, logical._compoundCount);
        write_unsigned_le<std::uint32_t>(bytes, fixed_bytes + 12,
                                         static_cast<std::uint32_t>(logical._compoundFields.size()));
        for (std::size_t index = 0; index < logical._compoundFields.size(); ++index)
        {
          write_unsigned_le<std::uint32_t>(bytes, fixed_bytes + 16 + index * 4,
                                             static_cast<std::uint32_t>(logical._compoundFields[index]));
        }
        return;
      }
      if (pool_field_kind(logical._kind))
      {
        write_unsigned_le<std::uint32_t>(bytes, fixed_bytes + 8, logical._textLimit);
        return;
      }
      if (descriptor._logical._kind != FieldLogicalKind::Enumeration)
      {
        return;
      }
      const auto& entries = descriptor._logical._enumerators;
      std::vector<const EnumeratorDescriptor*> ordered;
      ordered.reserve(entries.size());
      for (const auto& entry : entries)
      {
        ordered.push_back(&entry);
      }
      std::sort(ordered.begin(), ordered.end(), [](const auto* left, const auto* right)
      {
        return left->_value < right->_value;
      });
      write_unsigned_le<std::uint64_t>(bytes, fixed_bytes + 8, entries.size());
      auto cursor = fixed_bytes + 16 + entries.size() * 24;
      for (std::size_t index = 0; index < ordered.size(); ++index)
      {
        const auto& entry = *ordered[index];
        const auto entryOffset = fixed_bytes + 16 + index * 24;
        write_unsigned_le<std::uint64_t>(bytes, entryOffset, number_bits(entry._value));
        write_unsigned_le<std::uint64_t>(bytes, entryOffset + 8, begin + cursor);
        write_unsigned_le<std::uint64_t>(bytes, entryOffset + 16, entry._name.size());
        for (const auto character : entry._name)
        {
          bytes[cursor++] = static_cast<std::byte>(static_cast<unsigned char>(character));
        }
      }
    }

    std::uint64_t bound_bits(const FieldBound& bound)
    {
      return std::visit([](auto value)
      {
        if constexpr (std::is_same_v<decltype(value), double>)
        {
          return std::bit_cast<std::uint64_t>(value);
        }
        else
        {
          return static_cast<std::uint64_t>(value);
        }
      }, bound);
    }

    std::string_view constraint_text(const std::optional<std::string>& value)
    {
      return value ? std::string_view{*value} : std::string_view{};
    }

    void write_constraints(std::span<std::byte> bytes, const FieldDescriptor& descriptor, std::size_t end)
    {
      const auto& constraints = descriptor._constraints;
      const auto pattern = constraint_text(constraints._pattern);
      const auto units = constraint_text(constraints._units);
      const auto footer = end - field_constraint_footer_bytes;
      auto cursor = footer - pattern.size() - units.size();
      for (auto text : {pattern, units})
      {
        for (const auto byte : std::as_bytes(std::span{text}))
        {
          bytes[cursor++] = byte;
        }
      }
      std::uint16_t mask{};
      if (constraints._minimum)
      {
        mask |= minimum_present;
        write_unsigned_le(bytes, footer + 8, bound_bits(normalized_bound(descriptor, *constraints._minimum,
                                                                         ErrorCode::InvalidArgument, "field.minimum")));
      }
      if (constraints._maximum)
      {
        mask |= maximum_present;
        write_unsigned_le(bytes, footer + 16, bound_bits(normalized_bound(descriptor, *constraints._maximum,
                                                                          ErrorCode::InvalidArgument, "field.maximum")));
      }
      if (constraints._pattern)
      {
        mask |= pattern_present;
      }
      if (constraints._units)
      {
        mask |= units_present;
      }
      write_unsigned_le<std::uint16_t>(bytes, footer, 1);
      write_unsigned_le(bytes, footer + 2, mask);
      write_unsigned_le(bytes, footer + 24, static_cast<std::uint32_t>(pattern.size()));
      write_unsigned_le(bytes, footer + 28, static_cast<std::uint32_t>(units.size()));
    }

    void write_attributes(std::span<std::byte> bytes, const FieldDescriptor& descriptor,
                            std::uint64_t begin, std::uint64_t attributeBytes)
    {
      if (attributeBytes == 0)
      {
        return;
      }
      std::uint16_t flags{};
      if (descriptor._logical._kind != FieldLogicalKind::None)
      {
        flags |= logical_attributes;
        write_logical_attributes(bytes, descriptor, begin);
      }
      if (!descriptor._constraints.empty())
      {
        flags |= constraint_attributes;
        write_constraints(bytes, descriptor, fixed_bytes + host_size(attributeBytes, ErrorCode::InvalidArgument));
      }
      write_unsigned_le(bytes, 66, flags);
      write_unsigned_le<std::uint64_t>(bytes, 72, begin + fixed_bytes);
      write_unsigned_le<std::uint64_t>(bytes, 80, attributeBytes);
    }

    void read_logical_attributes(std::span<const std::byte> bytes, FieldDescriptor& descriptor,
                                 std::uint64_t begin, std::size_t attributeEnd)
    {
      const auto length = attributeEnd - fixed_bytes;
      codec_require(length >= 8, ErrorCode::IoError, "field.attributes", "Truncated logical attribute header");
      codec_require(read_unsigned_le<std::uint16_t>(bytes, fixed_bytes) == 1,
              ErrorCode::IoError, "field.attributes.version", "Unknown required logical attribute encoding");
      const auto kind = wire::decode(read_unsigned_le<std::uint16_t>(bytes, fixed_bytes + 2), wire::logical_kinds, 0);
      codec_require(kind && *kind != FieldLogicalKind::None, ErrorCode::IoError,
                    "field.logical.kind", "Unknown required logical Field kind");
      descriptor._logical._kind = *kind;
      if (read_unsigned_le<std::uint32_t>(bytes, fixed_bytes + 4) != 0)
      {
        codec_require(bytes[fixed_bytes + 7] == std::byte{0}, ErrorCode::IoError, "field.attributes.reserved",
                "Logical attribute reserved bytes must be zero");
        const auto dateShape = wire::decode(std::to_integer<std::uint16_t>(bytes[fixed_bytes + 4]), wire::date_shapes, 0);
        const auto clockNotation = wire::decode(std::to_integer<std::uint16_t>(bytes[fixed_bytes + 5]), wire::clock_notations, 0);
        const auto zone = wire::decode(std::to_integer<std::uint16_t>(bytes[fixed_bytes + 6]), wire::zone_representations, 0);
        codec_require(dateShape.has_value(), ErrorCode::IoError, "field.shape", "Unknown stored Date shape");
        codec_require(clockNotation.has_value(), ErrorCode::IoError, "field.notation", "Unknown stored Time notation");
        codec_require(zone.has_value(), ErrorCode::IoError, "field.zone", "Unknown stored zone representation");
        descriptor._logical._dateShape = *dateShape;
        descriptor._logical._clockNotation = *clockNotation;
        descriptor._logical._zone = *zone;
        check_temporal_settings(descriptor._logical, ErrorCode::IoError);
      }
      if (compound_kind(*kind))
      {
        const auto code = ErrorCode::IoError;
        codec_require(length >= 16, code, "field.attributes", "Truncated compound Field attribute header");
        auto& logical = descriptor._logical;
        logical._compoundCount = read_unsigned_le<std::uint32_t>(bytes, fixed_bytes + 8);
        const auto members = read_unsigned_le<std::uint32_t>(bytes, fixed_bytes + 12);
        check_compound_shape(*kind, logical._compoundCount, members, code);
        codec_require(length == 16 + std::uint64_t{members} * 4, code, "field.attributes",
                "Compound child IDs must exactly fill the attribute block");
        logical._compoundFields.reserve(host_size(members, code));
        for (std::size_t index = 0; index < members; ++index)
        {
          const auto child = static_cast<FieldId>(read_unsigned_le<std::uint32_t>(bytes, fixed_bytes + 16 + index * 4));
          codec_require(valid_field_id(child) && child != descriptor._id, code, "field.compound_fields",
                  "A compound Field requires valid child IDs distinct from its own identity");
          logical._compoundFields.push_back(child);
        }
        return;
      }
      if (pool_field_kind(*kind))
      {
        codec_require(length == 16 && read_unsigned_le<std::uint32_t>(bytes, fixed_bytes + 12) == 0,
                ErrorCode::IoError, "field.attributes", "Invalid pooled Field attribute length or reserved bytes");
        descriptor._logical._textLimit = read_unsigned_le<std::uint32_t>(bytes, fixed_bytes + 8);
        return;
      }
      if (descriptor._logical._kind != FieldLogicalKind::Enumeration)
      {
        codec_require(length == 8, ErrorCode::IoError, "field.attributes", "Unexpected logical attribute trailing bytes");
        return;
      }
      codec_require(length >= 16, ErrorCode::IoError, "field.enumerators", "Truncated enumeration header");
      const auto shape = integer_shape(descriptor._base);
      codec_require(shape && descriptor._size == shape->_bytes, ErrorCode::IoError, "field.logical",
              "An enumeration requires integer storage of the exact width");
      const auto count = read_unsigned_le<std::uint64_t>(bytes, fixed_bytes + 8);
      const auto entryBytes = checked_multiply(count, 24);
      codec_require(count != 0 && entryBytes && *entryBytes <= length - 16,
              ErrorCode::IoError, "field.enumerators", "Enumeration entry array exceeds its attributes");
      auto cursor = fixed_bytes + 16 + host_size(*entryBytes, ErrorCode::IoError);
      std::set<std::string_view> names;
      std::optional<EnumerationNumber> previous;
      // Validate the complete borrowed block before reserving an owning list or
      // copying labels. Entry counts cannot direct reads outside this record.
      for (std::size_t index = 0; index < count; ++index)
      {
        const auto entryOffset = fixed_bytes + 16 + index * 24;
        const auto path = "field.enumerators[" + std::to_string(index) + "]";
        const auto number = decode_number(read_unsigned_le<std::uint64_t>(bytes, entryOffset),
                                          *shape, ErrorCode::IoError, path + ".value");
        codec_require(!previous || *previous < number, ErrorCode::IoError, path + ".value",
                "Stored enumerators must have distinct values in ascending numeric order");
        previous = number;
        const auto labelReference = read_unsigned_le<std::uint64_t>(bytes, entryOffset + 8);
        const auto labelLength = read_unsigned_le<std::uint64_t>(bytes, entryOffset + 16);
        codec_require(labelLength != 0 && labelReference == begin + cursor && labelLength <= attributeEnd - cursor,
                ErrorCode::IoError, path + ".name", "Enumerator label is outside its canonical attributes block");
        const auto label = std::string_view{reinterpret_cast<const char*>(bytes.data() + cursor),
                                            static_cast<std::size_t>(labelLength)};
        const auto namePath = path + ".name";
        value_or_throw<CodecFailure>(validate_metadata_text(label, true, true, namePath.c_str(), ErrorCode::IoError));
        codec_require(names.insert(label).second, ErrorCode::IoError, namePath, "Enumerator labels must be unique");
        cursor += static_cast<std::size_t>(labelLength);
      }
      codec_require(cursor == attributeEnd, ErrorCode::IoError, "field.attributes",
              "Unexpected enumeration attribute trailing bytes");
      auto& entries = descriptor._logical._enumerators;
      entries.reserve(host_size(count, ErrorCode::IoError));
      for (std::size_t index = 0; index < count; ++index)
      {
        const auto entryOffset = fixed_bytes + 16 + index * 24;
        const auto labelOffset = read_unsigned_le<std::uint64_t>(bytes, entryOffset + 8) - begin;
        const auto labelLength = read_unsigned_le<std::uint64_t>(bytes, entryOffset + 16);
        entries.push_back(EnumeratorDescriptor{
            std::string{reinterpret_cast<const char*>(bytes.data() + static_cast<std::size_t>(labelOffset)),
                          static_cast<std::size_t>(labelLength)},
            decode_number(read_unsigned_le<std::uint64_t>(bytes, entryOffset), *shape, ErrorCode::IoError,
                          "field.enumerators")});
      }
    }

    FieldBound decode_bound(const FieldDescriptor& descriptor, std::uint64_t bits, std::string_view path)
    {
      FieldBound decoded;
      if (floating_bound(descriptor))
      {
        decoded = std::bit_cast<double>(bits);
      }
      else if (const auto shape = integer_bound_shape(descriptor); shape && shape->_signed)
      {
        decoded = signed_from_bits<std::int64_t>(bits);
      }
      else
      {
        decoded = bits;
      }
      const auto normal = normalized_bound(descriptor, decoded, ErrorCode::IoError, path);
      codec_require(bound_bits(normal) == bits, ErrorCode::IoError, path, "Stored bound is not canonical");
      return normal;
    }

    void read_constraints(std::span<const std::byte> bytes, FieldDescriptor& descriptor,
                          std::uint64_t begin, std::size_t end, bool hasLogical)
    {
      constexpr auto code = ErrorCode::IoError;
      codec_require(end - fixed_bytes >= field_constraint_footer_bytes, code, "field.constraints",
                    "Truncated Field constraint footer");
      const auto footer = end - field_constraint_footer_bytes;
      const auto mask = read_unsigned_le<std::uint16_t>(bytes, footer + 2);
      constexpr auto known = minimum_present | maximum_present | pattern_present | units_present;
      codec_require(read_unsigned_le<std::uint16_t>(bytes, footer) == 1 && mask != 0 && (mask & ~known) == 0 &&
                    read_unsigned_le<std::uint32_t>(bytes, footer + 4) == 0, code, "field.constraints",
                    "Invalid Field constraint version, mask, or reserved bytes");
      const auto patternBytes = read_unsigned_le<std::uint32_t>(bytes, footer + 24);
      const auto unitsBytes = read_unsigned_le<std::uint32_t>(bytes, footer + 28);
      const auto textBytes = std::uint64_t{patternBytes} + unitsBytes;
      codec_require(textBytes <= footer - fixed_bytes && patternBytes <= max_field_pattern_bytes &&
                    ((mask & pattern_present) || patternBytes == 0) && ((mask & units_present) != 0) == (unitsBytes != 0),
                    code, "field.constraints", "Field constraint strings exceed their canonical attributes block");
      const auto textBegin = footer - static_cast<std::size_t>(textBytes);
      if (hasLogical)
      {
        read_logical_attributes(bytes, descriptor, begin, textBegin);
      }
      else
      {
        codec_require(textBegin == fixed_bytes, code, "field.constraints", "Unexpected bytes before constraint text");
      }
      auto& constraints = descriptor._constraints;
      const auto minimumBits = read_unsigned_le<std::uint64_t>(bytes, footer + 8);
      const auto maximumBits = read_unsigned_le<std::uint64_t>(bytes, footer + 16);
      codec_require(((mask & minimum_present) || minimumBits == 0) && ((mask & maximum_present) || maximumBits == 0),
                    code, "field.constraints", "Absent bounds require zeroed storage");
      if (mask & minimum_present)
      {
        constraints._minimum = decode_bound(descriptor, minimumBits, "field.minimum");
      }
      if (mask & maximum_present)
      {
        constraints._maximum = decode_bound(descriptor, maximumBits, "field.maximum");
      }
      const auto* text = reinterpret_cast<const char*>(bytes.data() + textBegin);
      if (mask & pattern_present)
      {
        constraints._pattern.emplace(text, patternBytes);
      }
      if (mask & units_present)
      {
        constraints._units.emplace(text + patternBytes, unitsBytes);
      }
    }

    std::size_t read_attributes(std::span<const std::byte> bytes, FieldDescriptor& descriptor,
                                 std::uint64_t begin)
    {
      constexpr auto code = ErrorCode::IoError;
      const auto flags = read_unsigned_le<std::uint16_t>(bytes, 66);
      const auto reference = read_unsigned_le<std::uint64_t>(bytes, 72);
      const auto length = read_unsigned_le<std::uint64_t>(bytes, 80);
      if (flags == 0)
      {
        codec_require(reference == 0 && length == 0, code, "field.attributes",
                      "A Field without attributes requires an empty attributes slice");
        return fixed_bytes;
      }
      codec_require((flags & ~(logical_attributes | constraint_attributes)) == 0,
                    code, "field.flags", "Unknown required Field flags");
      codec_require(reference == begin + fixed_bytes && length <= bytes.size() - fixed_bytes,
                    code, "field.attributes", "Field attributes exceed their canonical owning body");
      const auto end = fixed_bytes + host_size(length, code);
      if (flags & constraint_attributes)
      {
        read_constraints(bytes, descriptor, begin, end, (flags & logical_attributes) != 0);
      }
      else
      {
        read_logical_attributes(bytes, descriptor, begin, end);
      }
      return end;
    }

    void write_common(std::span<std::byte> bytes, std::uint64_t key, const RegistrationMetadata& registration)
    {
      write_unsigned_le<std::uint64_t>(bytes, 0, key);
      write_unsigned_le<std::uint16_t>(bytes, 8, static_cast<std::uint16_t>(registration._createdBy));
      write_unsigned_le<std::uint64_t>(bytes, 16,
          static_cast<std::uint64_t>(registration._createdAt.time_since_epoch().count()));
      write_unsigned_le<std::uint64_t>(bytes, 24, registration._revision);
    }

    RegistrationMetadata read_common(std::span<const std::byte> bytes)
    {
      codec_require(all_zero(bytes.subspan(10, 6)), ErrorCode::IoError, "definition.reserved",
              "Definition state/reserved bytes must be zero");
      RegistrationMetadata registration;
      registration._createdBy = static_cast<TaskId>(read_unsigned_le<std::uint16_t>(bytes, 8));
      registration._createdAt = UtcTimestamp{std::chrono::nanoseconds{
          std::bit_cast<std::int64_t>(read_unsigned_le<std::uint64_t>(bytes, 16))}};
      registration._revision = read_unsigned_le<std::uint64_t>(bytes, 24);
      check_registration(registration, ErrorCode::IoError);
      return registration;
    }
  } // namespace

  OperationResult validate_field_descriptor(const FieldDescriptor& descriptor)
  {
    try
    {
      check_field(descriptor, ErrorCode::InvalidArgument);
      static_cast<void>(host_size(field_body_bytes(descriptor, ErrorCode::InvalidArgument), ErrorCode::InvalidArgument));
      return std::monostate{};
    }
    catch (const CodecFailure& failure)
    {
      return failure._error;
    }
    catch (const std::bad_alloc&)
    {
      return Error{ErrorCode::CapacityExceeded, "Insufficient memory to validate Field metadata", "field.memory"};
    }
  }

  Result<FieldDescriptor> canonicalize_field_descriptor(const FieldDescriptor& descriptor)
  {
    try
    {
      check_field(descriptor, ErrorCode::InvalidArgument);
      static_cast<void>(host_size(field_body_bytes(descriptor, ErrorCode::InvalidArgument), ErrorCode::InvalidArgument));
      FieldDescriptor normalized = descriptor;
      auto& entries = normalized._logical._enumerators;
      std::sort(entries.begin(), entries.end(), [](const auto& left, const auto& right)
      {
        return left._value < right._value;
      });
      if (normalized._constraints._minimum)
      {
        normalized._constraints._minimum = normalized_bound(descriptor, *normalized._constraints._minimum,
                                                            ErrorCode::InvalidArgument, "field.minimum");
      }
      if (normalized._constraints._maximum)
      {
        normalized._constraints._maximum = normalized_bound(descriptor, *normalized._constraints._maximum,
                                                            ErrorCode::InvalidArgument, "field.maximum");
      }
      return normalized;
    }
    catch (const CodecFailure& failure)
    {
      return failure._error;
    }
    catch (const std::bad_alloc&)
    {
      return Error{ErrorCode::CapacityExceeded, "Insufficient memory to own Field metadata", "field.memory"};
    }
    catch (const std::length_error&)
    {
      return Error{ErrorCode::CapacityExceeded, "Field metadata exceeds a native container limit", "field.memory"};
    }
  }

  Result<std::uint64_t> field_definition_body_bytes(const FieldDescriptor& descriptor)
  {
    try
    {
      check_field(descriptor, ErrorCode::InvalidArgument);
      const auto bytes = field_body_bytes(descriptor, ErrorCode::InvalidArgument);
      static_cast<void>(host_size(bytes, ErrorCode::InvalidArgument));
      return bytes;
    }
    catch (const CodecFailure& failure)
    {
      return failure._error;
    }
    catch (const std::bad_alloc&)
    {
      return Error{ErrorCode::CapacityExceeded, "Insufficient memory to validate Field metadata", "field.memory"};
    }
  }

  bool field_requires_basic_fields(const FieldDescriptor& descriptor)
  {
    return descriptor._base == EFieldBase::BASE_INT8 || descriptor._logical._kind != FieldLogicalKind::None;
  }

  OperationResult validate_message_descriptor(const MessageDescriptor& descriptor)
  {
    try
    {
      check_schema(descriptor, ErrorCode::InvalidArgument);
      return std::monostate{};
    }
    catch (const CodecFailure& failure)
    {
      return failure._error;
    }
  }

  Result<std::vector<std::byte>> encode_field_definition(const FieldDefinition& definition,
                                                        std::uint64_t recordOffset)
  {
    try
    {
      check_field(definition._descriptor, ErrorCode::InvalidArgument);
      check_registration(definition._registration, ErrorCode::InvalidArgument);
      const auto bodyBytes = field_body_bytes(definition._descriptor, ErrorCode::InvalidArgument);
      static_cast<void>(host_size(bodyBytes, ErrorCode::InvalidArgument));
      const auto begin = body_begin(recordOffset, bodyBytes, ErrorCode::InvalidArgument);
      const auto attributeBytes = attributes_bytes(definition._descriptor, ErrorCode::InvalidArgument);
      auto bytes = encode_text(fixed_bytes + attributeBytes,
          definition._descriptor._name, definition._descriptor._doc, recordOffset);
      write_common(bytes, static_cast<std::uint32_t>(definition._descriptor._id), definition._registration);
      write_unsigned_le<std::uint16_t>(bytes, 64, base_code(definition._descriptor._base, ErrorCode::InvalidArgument));
      write_unsigned_le<std::uint32_t>(bytes, 68, definition._descriptor._size);
      write_attributes(bytes, definition._descriptor, begin, attributeBytes);
      return bytes;
    }
    catch (const CodecFailure& failure)
    {
      return failure._error;
    }
    catch (const std::bad_alloc&)
    {
      return Error{ErrorCode::CapacityExceeded, "Insufficient memory to encode Field metadata", "field.memory"};
    }
    catch (const std::length_error&)
    {
      return Error{ErrorCode::CapacityExceeded, "Field metadata exceeds a native container limit", "field.memory"};
    }
  }

  Result<FieldDefinition> decode_field_definition(std::span<const std::byte> immutableBody,
                                                  std::uint64_t recordOffset)
  {
    try
    {
      codec_require(immutableBody.size() >= fixed_bytes, ErrorCode::IoError, "field.definition", "Truncated Field body");
      const auto begin = body_begin(recordOffset, immutableBody.size(), ErrorCode::IoError);
      const auto key = read_unsigned_le<std::uint64_t>(immutableBody, 0);
      codec_require(key <= std::numeric_limits<std::uint32_t>::max() && valid_field_id(static_cast<std::uint32_t>(key)),
              ErrorCode::IoError, "field.id", "Stored Field identity is not a full 0xEE-prefixed u32");
      FieldDefinition definition;
      definition._registration = read_common(immutableBody);
      definition._descriptor._id = static_cast<FieldId>(static_cast<std::uint32_t>(key));
      definition._descriptor._base = decode_base(read_unsigned_le<std::uint16_t>(immutableBody, 64));
      definition._descriptor._size = read_unsigned_le<std::uint32_t>(immutableBody, 68);
      const auto cursor = read_attributes(immutableBody, definition._descriptor, begin);
      auto strings = decode_text(immutableBody, cursor, begin, "field.name", "field.doc");
      definition._descriptor._name = std::move(strings[0]);
      definition._descriptor._doc = std::move(strings[1]);
      check_field(definition._descriptor, ErrorCode::IoError);
      return definition;
    }
    catch (const CodecFailure& failure)
    {
      return failure._error;
    }
    catch (const std::bad_alloc&)
    {
      return Error{ErrorCode::CapacityExceeded, "Insufficient memory to decode Field metadata", "field.memory"};
    }
    catch (const std::length_error&)
    {
      return Error{ErrorCode::CapacityExceeded, "Field metadata exceeds a native container limit", "field.memory"};
    }
  }

  Result<std::vector<std::byte>> encode_schema_definition(const SchemaDefinition& definition,
                                                         std::uint64_t recordOffset)
  {
    try
    {
      check_schema(definition._descriptor, ErrorCode::InvalidArgument);
      check_registration(definition._registration, ErrorCode::InvalidArgument);
      const auto arrayBytes = checked_multiply(definition._descriptor._fields.size(), 4);
      const auto prefix = arrayBytes ? checked_add(fixed_bytes, *arrayBytes) : std::nullopt;
      codec_require(prefix.has_value(), ErrorCode::InvalidArgument, "message.fields", "Schema Field array length overflows");
      auto bytes = encode_text(*prefix, definition._descriptor._name, definition._descriptor._doc, recordOffset);
      const auto schema = definition._descriptor._schema;
      write_common(bytes, angaria::detail::schema_key(schema),
                    definition._registration);
      write_unsigned_le<std::uint16_t>(bytes, 64, static_cast<std::uint16_t>(schema._type));
      write_unsigned_le<std::uint16_t>(bytes, 66, *wire::encode(definition._descriptor._payloadProfile,
          wire::payload_profiles, 0));
      write_unsigned_le<std::uint32_t>(bytes, 68, schema._version);
      if (definition._descriptor._payloadProfile == PayloadProfile::BoundedBytes)
      {
        write_unsigned_le<std::uint64_t>(bytes, 72, *definition._descriptor._maxPayloadBytes);
        const auto format = definition._descriptor.payload_format();
        if (format != PayloadFormat::OpaqueBytes)
        {
          write_unsigned_le<std::uint64_t>(bytes, 80, *wire::encode(format, wire::payload_formats));
        }
      }
      else if (!definition._descriptor._fields.empty())
      {
        write_unsigned_le<std::uint64_t>(bytes, 72, recordOffset + 64 + fixed_bytes);
        write_unsigned_le<std::uint64_t>(bytes, 80, definition._descriptor._fields.size());
        for (std::size_t index = 0; index < definition._descriptor._fields.size(); ++index)
        {
          write_unsigned_le<std::uint32_t>(bytes, fixed_bytes + index * 4,
              static_cast<std::uint32_t>(definition._descriptor._fields[index]));
        }
      }
      return bytes;
    }
    catch (const CodecFailure& failure)
    {
      return failure._error;
    }
  }

  Result<SchemaDefinition> decode_schema_definition(std::span<const std::byte> immutableBody,
                                                    std::uint64_t recordOffset)
  {
    try
    {
      codec_require(immutableBody.size() >= fixed_bytes, ErrorCode::IoError, "message.definition", "Truncated Schema body");
      const auto begin = body_begin(recordOffset, immutableBody.size(), ErrorCode::IoError);
      const auto profile = wire::decode(read_unsigned_le<std::uint16_t>(immutableBody, 66), wire::payload_profiles, 0);
      codec_require(profile.has_value(), ErrorCode::IoError, "message.payload_profile", "Unknown stored schema payload profile");
      SchemaDefinition definition;
      definition._registration = read_common(immutableBody);
      auto& descriptor = definition._descriptor;
      descriptor._schema._type = static_cast<MessageType>(read_unsigned_le<std::uint16_t>(immutableBody, 64));
      descriptor._schema._version = read_unsigned_le<std::uint32_t>(immutableBody, 68);
      const auto expectedKey = angaria::detail::schema_key(descriptor._schema);
      codec_require(descriptor._schema._type != MessageType::Invalid && descriptor._schema._version != 0 &&
                  read_unsigned_le<std::uint64_t>(immutableBody, 0) == expectedKey,
              ErrorCode::IoError, "message.schema", "Stored Schema key and type/version disagree");
      const auto profileValue = read_unsigned_le<std::uint64_t>(immutableBody, 72);
      const auto countOrFormat = read_unsigned_le<std::uint64_t>(immutableBody, 80);
      descriptor._payloadProfile = *profile;
      std::uint64_t count{};
      if (*profile == PayloadProfile::BoundedBytes)
      {
        // Zero is the canonical spelling of the default OpaqueBytes label.
        // FIX TagValue and SBE use their shared payload-format wire codes.
        if (countOrFormat != 0)
        {
          const auto format = countOrFormat <= std::numeric_limits<std::uint16_t>::max() ?
              wire::decode(static_cast<std::uint16_t>(countOrFormat), wire::payload_formats) : std::nullopt;
          codec_require(format && *format != PayloadFormat::OpaqueBytes && wire::is_bounded_payload_format(*format),
                  ErrorCode::IoError, "message.payload_format", "Invalid stored bounded-byte format word");
          descriptor._payloadFormat = *format;
        }
        check_bounded_maximum(profileValue, ErrorCode::IoError);
        descriptor._maxPayloadBytes = profileValue;
      }
      else
      {
        count = countOrFormat;
        codec_require(profileValue == (count == 0 ? 0 : begin + fixed_bytes), ErrorCode::IoError,
                "message.fields", "Schema Field array is outside its canonical owning body");
      }
      const auto arrayBytes = checked_multiply(count, 4);
      codec_require(arrayBytes && *arrayBytes <= immutableBody.size() - fixed_bytes,
              ErrorCode::IoError, "message.fields", "Schema Field array exceeds its owning body");
      const auto cursor = fixed_bytes + host_size(*arrayBytes, ErrorCode::IoError);
      for (std::size_t index = 0; index < count; ++index)
      {
        codec_require(valid_field_id(read_unsigned_le<std::uint32_t>(immutableBody, fixed_bytes + index * 4)),
                ErrorCode::IoError, "message.fields", "Stored Schema Field identity loses its 0xEE prefix");
      }
      auto strings = decode_text(immutableBody, cursor, begin, "message.name", "message.doc");
      descriptor._name = std::move(strings[0]);
      descriptor._doc = std::move(strings[1]);
      descriptor._fields.resize(host_size(count, ErrorCode::IoError));
      for (std::size_t index = 0; index < descriptor._fields.size(); ++index)
      {
        descriptor._fields[index] = static_cast<FieldId>(read_unsigned_le<std::uint32_t>(immutableBody, fixed_bytes + index * 4));
      }
      return definition;
    }
    catch (const CodecFailure& failure)
    {
      return failure._error;
    }
  }
} // namespace angaria::detail::mapped
