#pragma once

#include "angaria/descriptors.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>

namespace angaria::detail
{
  // Storage facts only. Logical Field rules, capability admission, and the
  // caller's diagnostic/error policy remain with the owning operation.
  struct IntegerShape
  {
    bool _signed{};
    unsigned _bytes{};

    bool operator==(const IntegerShape&) const = default;
  };

  constexpr std::optional<IntegerShape> integer_shape(EFieldBase base)
  {
    switch (base)
    {
    case EFieldBase::BASE_INT8: return IntegerShape{true, 1};
    case EFieldBase::BASE_BYTE: return IntegerShape{false, 1};
    case EFieldBase::BASE_INT16: return IntegerShape{true, 2};
    case EFieldBase::BASE_UINT16: return IntegerShape{false, 2};
    case EFieldBase::BASE_INT32: return IntegerShape{true, 4};
    case EFieldBase::BASE_UINT32: return IntegerShape{false, 4};
    case EFieldBase::BASE_INT64: return IntegerShape{true, 8};
    case EFieldBase::BASE_UINT64: return IntegerShape{false, 8};
    default: return std::nullopt;
    }
  }

  constexpr std::optional<std::uint32_t> scalar_width(EFieldBase base)
  {
    if (const auto integer = integer_shape(base))
    {
      return integer->_bytes;
    }
    switch (base)
    {
    case EFieldBase::BASE_CHAR: return 1;
    case EFieldBase::BASE_FLOAT32: return 4;
    case EFieldBase::BASE_FLOAT64: return 8;
    default: return std::nullopt;
    }
  }

  inline constexpr std::array duration_bases{
      EFieldBase::BASE_YEARS, EFieldBase::BASE_MONTHS, EFieldBase::BASE_DAYS,
      EFieldBase::BASE_HOURS, EFieldBase::BASE_MINS, EFieldBase::BASE_SECS,
      EFieldBase::BASE_MILLISECS, EFieldBase::BASE_MICROSECS, EFieldBase::BASE_NANOSECS};

  constexpr EFieldBase duration_base(DurationUnit unit)
  {
    const auto index = static_cast<std::size_t>(unit);
    return index < duration_bases.size() ? duration_bases[index] : EFieldBase::BASE_NONE;
  }

  constexpr std::optional<DurationUnit> duration_unit(EFieldBase base)
  {
    for (std::size_t index = 0; index < duration_bases.size(); ++index)
    {
      if (base == duration_bases[index])
      {
        return static_cast<DurationUnit>(index);
      }
    }
    return std::nullopt;
  }

  constexpr std::uint32_t date_width(DateShape shape)
  {
    switch (shape)
    {
    case DateShape::CalendarDate: return 4;
    case DateShape::YearMonth: return 3;
    case DateShape::Year:
    case DateShape::MonthDay: return 2;
    }
    return 0;
  }

  inline constexpr std::uint32_t max_symbol_characters = 64;
  inline constexpr std::uint32_t default_utf8_string_bytes = 1048576;

  constexpr bool pool_field_kind(FieldLogicalKind kind)
  {
    return kind == FieldLogicalKind::Symbol || kind == FieldLogicalKind::Utf8String;
  }

  constexpr std::optional<IntegerShape> integer_bound_shape(const FieldDescriptor& field)
  {
    switch (field._logical._kind)
    {
    case FieldLogicalKind::None: return integer_shape(field._base);
    case FieldLogicalKind::Sequence: return IntegerShape{false, 8};
    case FieldLogicalKind::Duration: return IntegerShape{true, 8};
    default: return std::nullopt;
    }
  }

  constexpr bool floating_bound(const FieldDescriptor& field)
  {
    return field._logical._kind == FieldLogicalKind::None &&
           (field._base == EFieldBase::BASE_FLOAT32 || field._base == EFieldBase::BASE_FLOAT64);
  }

  constexpr FieldBound canonical_field_bound(const FieldDescriptor& field, FieldBound bound)
  {
    if (auto* value = std::get_if<double>(&bound))
    {
      constexpr double limit = std::numeric_limits<float>::max();
      if (field._base == EFieldBase::BASE_FLOAT32 && *value >= -limit && *value <= limit)
      {
        *value = static_cast<double>(static_cast<float>(*value));
      }
      if (*value == 0.0)
      {
        *value = 0.0;
      }
    }
    return bound;
  }

  constexpr std::optional<std::uint32_t> advanced_field_width(const FieldDescriptor& field)
  {
    const auto& logical = field._logical;
    const auto zoneBytes = logical._zone == ZoneRepresentation::RecordedOffset ? 4u : 0u;
    const auto require_base = [&field](EFieldBase base, std::uint32_t width) -> std::optional<std::uint32_t>
    {
      return field._base == base ? std::optional{width} : std::nullopt;
    };
    switch (logical._kind)
    {
    case FieldLogicalKind::Bits:
      if (field._size == 16 || field._size == 32)
      {
        return require_base(EFieldBase::BASE_BYTES, field._size);
      }
      return std::nullopt;
    case FieldLogicalKind::Date:
      return require_base(EFieldBase::BASE_DATE, date_width(logical._dateShape));
    case FieldLogicalKind::Time:
      return require_base(EFieldBase::BASE_TIME, 8 + zoneBytes);
    case FieldLogicalKind::DateTime:
      return require_base(EFieldBase::BASE_DATE, 12 + zoneBytes);
    case FieldLogicalKind::Timestamp:
      return require_base(EFieldBase::BASE_TIMESTAMP, 8 + zoneBytes);
    case FieldLogicalKind::Duration:
      return duration_unit(field._base) ? std::optional{8u} : std::nullopt;
    case FieldLogicalKind::Sequence:
      return require_base(EFieldBase::BASE_UINT64, 8);
    case FieldLogicalKind::Guid:
      return require_base(EFieldBase::BASE_BYTES, 16);
    case FieldLogicalKind::Symbol:
      return require_base(EFieldBase::BASE_SYMBOL, 4);
    case FieldLogicalKind::Utf8String:
      return require_base(EFieldBase::BASE_STRING, 8);
    default:
      return std::nullopt;
    }
  }
} // namespace angaria::detail
