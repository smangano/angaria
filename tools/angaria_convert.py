#!/usr/bin/env python3
"""Convert a configuration document to TOML and validate it with Angaria."""

import argparse
from decimal import Decimal
import json
import math
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from config_source import parse_xml, parse_yaml


MAX_INPUT_BYTES = 16 * 1024 * 1024
MAX_DEPTH = 32
BARE_KEY = re.compile(r"[A-Za-z0-9_-]+")


def json_object(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError(f"duplicate JSON key {key!r}")
        result[key] = value
    return result


def unsupported_json_constant(value):
    raise ValueError(f"non-finite JSON number {value}")


def json_integer(text):
    digits = text[1:] if text.startswith("-") else text
    if len(digits) > 19:
        raise ValueError("JSON integer is outside the signed 64-bit TOML integer range")
    return int(text)


def parse_json(text):
    return json.loads(text, object_pairs_hook=json_object, parse_int=json_integer, parse_float=Decimal,
                      parse_constant=unsupported_json_constant)


def quote(value):
    value.encode("utf-8", errors="strict")
    # TOML basic strings escape this control character as well as JSON's.
    return json.dumps(value, ensure_ascii=False).replace("\x7f", "\\u007f")


def toml_key(key):
    if not isinstance(key, str) or not BARE_KEY.fullmatch(key):
        raise ValueError(f"expected an Angaria configuration key, found {key!r}")
    return key


def scalar(value, path, depth):
    if depth > MAX_DEPTH:
        raise ValueError(f"{path} exceeds {MAX_DEPTH} levels")
    if type(value) is bool:
        return "true" if value else "false"
    if type(value) is int:
        if not -(1 << 63) <= value < (1 << 63):
            raise ValueError(f"{path} is outside the signed 64-bit TOML integer range")
        return str(value)
    if isinstance(value, Decimal):
        number = float(value)
        if not math.isfinite(number) or (number == 0 and not value.is_zero()):
            raise ValueError(f"{path} is outside the finite TOML floating-point range")
        return repr(number)
    if isinstance(value, str):
        return quote(value)
    if isinstance(value, list):
        if value and any(type(item) is not type(value[0]) for item in value):
            raise ValueError(f"{path} mixes array element types")
        return "[" + ", ".join(scalar(item, f"{path}[{index}]", depth + 1)
                               for index, item in enumerate(value)) + "]"
    raise ValueError(f"{path} has an unsupported TOML value ({type(value).__name__})")


def emit_table(table, path=(), depth=0):
    if depth > MAX_DEPTH:
        raise ValueError(f"{'.'.join(path)} exceeds {MAX_DEPTH} levels")
    sections = []
    for key, value in table.items():
        name = toml_key(key)
        full = (*path, name)
        if isinstance(value, dict):
            sections.append((full, [value], False))
        elif isinstance(value, list) and value and all(isinstance(item, dict) for item in value):
            sections.append((full, value, True))
        else:
            yield f"{name} = {scalar(value, '.'.join(full), depth + 1)}"
    for full, children, array in sections:
        dotted = ".".join(full)
        for child in children:
            yield ""
            yield f"[[{dotted}]]" if array else f"[{dotted}]"
            yield from emit_table(child, full, depth + 1)


def native_directory(document, source):
    session = document.get("session")
    directory = session.get("directory") if isinstance(session, dict) else None
    if isinstance(directory, str) and directory and not Path(directory).is_absolute():
        # Match std::filesystem::absolute(file).parent_path() in the common
        # loader. Preserve '..' so symlink components retain OS path semantics.
        source_base = (Path.cwd() / source).parent
        session["directory"] = os.path.join(source_base, directory)


def convert(source_format, source, output, validator, creator):
    with source.open("rb") as stream:
        payload = stream.read(MAX_INPUT_BYTES + 1)
    if len(payload) > MAX_INPUT_BYTES:
        raise ValueError(f"input exceeds {MAX_INPUT_BYTES} bytes")

    parse = {"json": parse_json, "yaml": parse_yaml, "xml": parse_xml}[source_format]
    document = parse(payload.decode("utf-8"))
    if not isinstance(document, dict):
        raise ValueError("expected an Angaria configuration object at the document root")
    native_directory(document, source)
    toml = "\n".join(emit_table(document)) + "\n"

    # Stage the entire result beside the output, validate through the native
    # loader, then publish it with an atomic hard link that refuses replacement.
    with tempfile.TemporaryDirectory(prefix=".angaria-convert-", dir=output.parent) as temporary:
        staged = Path(temporary) / "configuration.toml"
        staged.write_bytes(toml.encode("utf-8"))
        command = [str(validator.resolve()), "validate", str(staged)]
        if creator is not None:
            command.append(creator)
        validation = subprocess.run(command, stdin=subprocess.DEVNULL, capture_output=True)
        if validation.returncode != 0:
            details = validation.stderr.decode("utf-8", errors="replace").strip()
            raise ValueError(f"generated TOML was rejected: {details or f'validator exit {validation.returncode}'}")
        try:
            os.link(staged, output)
        except FileExistsError as error:
            raise ValueError(f"output already exists: {str(output)!r}") from error


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--validator", type=Path, default=Path(__file__).resolve().with_name("angaria_config"),
                        help="Path to the built angaria_config executable")
    parser.add_argument("--creator", help="Process Task to validate as the Session creator")
    parser.add_argument("format", choices=("yaml", "json", "xml"))
    parser.add_argument("input", type=Path)
    parser.add_argument("output", type=Path)
    options = parser.parse_args()
    try:
        convert(options.format, options.input, options.output, options.validator, options.creator)
    except (OSError, ValueError, RecursionError, ArithmeticError) as error:
        print(f"Configuration conversion failed for {str(options.input)!r}: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
