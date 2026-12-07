"""Read the YAML and XML configuration representations as plain values."""

from dataclasses import dataclass, field
from decimal import Decimal, InvalidOperation
import re
from typing import Optional
from xml.parsers import expat


MAX_DEPTH = 64
DECIMAL_INTEGER = re.compile(r"[+-]?[0-9]+")
OCTAL_INTEGER = re.compile(r"0o[0-7]+")
HEX_INTEGER = re.compile(r"0x[0-9a-fA-F]+")
DECIMAL_FLOAT = re.compile(r"[+-]?(?:[0-9]+(?:\.[0-9]*)?|\.[0-9]+)(?:[eE][+-]?[0-9]+)?")
YAML_DATE = re.compile(r"[0-9]{4}-[0-9]{1,2}-[0-9]{1,2}(?:$|[ \tTt])")
YAML_TAG = "tag:yaml.org,2002:"
YAML_BOOLEANS = {"true": True, "True": True, "TRUE": True, "false": False, "False": False, "FALSE": False}
YAML_NULLS = {"", "~", "null", "Null", "NULL"}
XML_TYPES = {"integer", "float", "boolean", "string", "array", "table"}
XML_SPACE = " \t\r\n"


def _integer(text, base=10):
    digits = text.lstrip("+-") if base == 10 else text[2:]
    digits = digits.lstrip("0") or "0"
    # Bound the integer conversion even on Python versions that accept an
    # arbitrarily long decimal literal. Native TOML uses signed 64-bit values.
    if len(digits) > {8: 22, 10: 19, 16: 16}[base]:
        raise ValueError("Integer exceeds TOML's signed 64-bit range")
    result = int(digits, base)
    if text.startswith("-"):
        result = -result
    if not -(1 << 63) <= result < (1 << 63):
        raise ValueError("Integer exceeds TOML's signed 64-bit range")
    return result


def _decimal(text):
    if not DECIMAL_FLOAT.fullmatch(text):
        raise ValueError("Expected a finite decimal or exponent value")
    try:
        return Decimal(text)
    except InvalidOperation as error:
        raise ValueError("Decimal is outside the supported range") from error


def _yaml_integer(text):
    if DECIMAL_INTEGER.fullmatch(text):
        return _integer(text)
    if OCTAL_INTEGER.fullmatch(text):
        return _integer(text, 8)
    if HEX_INTEGER.fullmatch(text):
        return _integer(text, 16)
    raise ValueError("Expected a YAML decimal, octal (0o), or hexadecimal (0x) integer")


def _yaml_scalar(text, tag, style):
    if tag == YAML_TAG + "str" or (tag is None and style is not None):
        return text
    if tag == YAML_TAG + "int":
        return _yaml_integer(text)
    if tag == YAML_TAG + "float":
        return _decimal(text)
    if tag == YAML_TAG + "bool":
        if text not in YAML_BOOLEANS:
            raise ValueError("Expected a YAML true or false value")
        return YAML_BOOLEANS[text]
    if tag is not None:
        raise ValueError(f"Unsupported YAML scalar tag {tag!r}")
    if text in YAML_NULLS:
        raise ValueError("YAML null has no TOML value")
    if text in YAML_BOOLEANS:
        return YAML_BOOLEANS[text]
    if text.lower().lstrip("+-") in {".inf", ".nan"}:
        raise ValueError("YAML nonfinite numbers have no supported TOML value")
    if YAML_DATE.match(text):
        raise ValueError("Quote date-like YAML text to convert it as a string")
    if any(pattern.fullmatch(text) for pattern in (DECIMAL_INTEGER, OCTAL_INTEGER, HEX_INTEGER)):
        return _yaml_integer(text)
    if DECIMAL_FLOAT.fullmatch(text):
        return _decimal(text)
    return text


def parse_yaml(text):
    """Read one YAML 1.2-style document with no aliases or custom types."""
    try:
        import yaml
        from yaml import events
    except ImportError as error:
        raise ValueError("YAML conversion requires PyYAML from the converter requirements") from error

    stream = iter(yaml.parse(text, Loader=yaml.SafeLoader))

    def fail(event, message):
        mark = event.start_mark
        raise ValueError(f"YAML line {mark.line + 1}, column {mark.column + 1}: {message}")

    def read(event, depth):
        if depth > MAX_DEPTH:
            fail(event, f"YAML nesting exceeds {MAX_DEPTH} levels")
        if getattr(event, "anchor", None) is not None:
            fail(event, "YAML anchors and aliases are unsupported")
        if isinstance(event, events.ScalarEvent):
            try:
                return _yaml_scalar(event.value, event.tag, event.style)
            except ValueError as error:
                fail(event, str(error))
        if isinstance(event, events.SequenceStartEvent):
            if event.tag not in (None, YAML_TAG + "seq"):
                fail(event, f"Unsupported YAML sequence tag {event.tag!r}")
            values = []
            item = next(stream)
            while not isinstance(item, events.SequenceEndEvent):
                values.append(read(item, depth + 1))
                item = next(stream)
            return values
        if isinstance(event, events.MappingStartEvent):
            if event.tag not in (None, YAML_TAG + "map"):
                fail(event, f"Unsupported YAML mapping tag {event.tag!r}")
            values = {}
            key_event = next(stream)
            while not isinstance(key_event, events.MappingEndEvent):
                if not isinstance(key_event, events.ScalarEvent):
                    fail(key_event, "YAML mapping keys must be scalar strings")
                key = read(key_event, depth + 1)
                if not isinstance(key, str):
                    fail(key_event, "YAML mapping keys must be strings")
                if key == "<<":
                    fail(key_event, "YAML merge keys are unsupported")
                if key in values:
                    fail(key_event, f"Duplicate YAML mapping key {key!r}")
                values[key] = read(next(stream), depth + 1)
                key_event = next(stream)
            return values
        fail(event, "Expected a YAML value")

    try:
        next(stream)  # StreamStartEvent.
        document = next(stream)
        if not isinstance(document, events.DocumentStartEvent):
            fail(document, "Expected one YAML document")
        if document.version not in (None, (1, 2)) or document.tags:
            fail(document, "Only YAML 1.2 without tag directives is supported")
        result = read(next(stream), 1)
        next(stream)  # DocumentEndEvent.
        following = next(stream)
        if not isinstance(following, events.StreamEndEvent):
            fail(following, "Multiple YAML documents are unsupported")
        return result
    except yaml.YAMLError as error:
        raise ValueError(f"Invalid YAML: {error}") from error
    except RecursionError as error:
        raise ValueError(f"YAML nesting exceeds {MAX_DEPTH} levels") from error


@dataclass
class _XmlElement:
    name: str
    kind: Optional[str]
    text: list = field(default_factory=list)
    children: list = field(default_factory=list)


def parse_xml(text):
    """Read a <configuration> tree with named members and explicit arrays."""
    parser = expat.ParserCreate(namespace_separator=" ")
    parser.buffer_text = True
    stack = []
    result = None

    def fail(message):
        raise ValueError(f"XML line {parser.CurrentLineNumber}, column {parser.CurrentColumnNumber + 1}: {message}")

    def start(name, attributes):
        if len(stack) == MAX_DEPTH:
            fail(f"XML nesting exceeds {MAX_DEPTH} levels")
        kind = attributes.get("type")
        if set(attributes) - {"type"} or (kind is not None and kind not in XML_TYPES):
            fail(f"Unsupported XML attributes or type on <{name}>")
        if not stack:
            if name != "configuration" or kind not in (None, "table"):
                fail("Expected a <configuration> table root")
            kind = "table"
        else:
            parent = stack[-1]
            if parent.kind == "array" and name != "item":
                fail(f"XML array <{parent.name}> accepts only <item> elements")
            if parent.kind not in (None, "array", "table"):
                fail(f"XML scalar <{parent.name}> cannot contain elements")
        stack.append(_XmlElement(name, kind))

    def end(_name):
        nonlocal result
        element = stack.pop()
        content = "".join(element.text)
        kind = element.kind or ("table" if element.children else "string")
        if kind in ("array", "table"):
            if content.strip(XML_SPACE):
                fail(f"XML {kind} <{element.name}> cannot mix text and elements")
            if kind == "array":
                value = [child for _, child in element.children]
            else:
                value = dict(element.children)
                if len(value) != len(element.children):
                    fail(f"Duplicate XML table member in <{element.name}>")
        elif kind == "string":
            value = content
        else:
            scalar = content.strip(XML_SPACE)
            try:
                if kind == "integer":
                    if not DECIMAL_INTEGER.fullmatch(scalar):
                        raise ValueError("Expected a decimal integer")
                    value = _integer(scalar)
                elif kind == "float":
                    value = _decimal(scalar)
                else:
                    if scalar not in ("true", "false"):
                        raise ValueError("Expected true or false")
                    value = scalar == "true"
            except ValueError as error:
                fail(f"<{element.name}>: {error}")
        if stack:
            stack[-1].children.append((element.name, value))
        else:
            result = value

    def text_data(content):
        if stack:
            stack[-1].text.append(content)

    def declaration(version, encoding, _standalone):
        if version != "1.0" or (encoding is not None and encoding.lower() != "utf-8"):
            fail("Only UTF-8 XML 1.0 input is supported")

    def doctype(*_arguments):
        fail("XML DTDs and custom entities are unsupported")

    def namespace(*_arguments):
        fail("XML namespaces are unsupported")

    def instruction(*_arguments):
        fail("XML processing instructions are unsupported")

    parser.StartElementHandler = start
    parser.EndElementHandler = end
    parser.CharacterDataHandler = text_data
    parser.XmlDeclHandler = declaration
    parser.StartDoctypeDeclHandler = doctype
    parser.StartNamespaceDeclHandler = namespace
    parser.ProcessingInstructionHandler = instruction
    try:
        parser.Parse(text, True)
    except expat.ExpatError as error:
        raise ValueError(f"Invalid XML: {error}") from error
    return result
