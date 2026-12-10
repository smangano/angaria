#!/usr/bin/env python3
"""Exercise conversion and validation at the public tool boundary."""

import argparse
import json
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET
from pathlib import Path


def configuration():
    # The Queue and schema arrays deliberately encode application ordering.
    # The two float bounds also exercise type preservation against the loader.
    return {
        "config_version": 7,
        "session": {
            "name": 'Conversion München & "東京"',
            "application_version": "07",
            "directory": "sessions/primer session",
            "max_log_bytes": 1048576,
        },
        "limits": {
            "tasks": 8,
            "queues": 8,
            "source_sets": 4,
            "publishing_sets": 4,
            "memberships_per_set": 4,
            "fields": 16,
            "message_schemas": 8,
            "symbols": 0,
            "string_pool_bytes": 0,
        },
        "defaults": {"queue": {"ring_capacity": 8}, "source_set": {}},
        "tasks": [{"name": "Setup"}, {"name": "Feed", "producer_log_disk_limited": False}, {"name": "Consumer"}],
        "source_sets": [{"name": "ConsumerInputs", "owner": "Consumer"}],
        "queues": [
            {"name": "FeedToConsumer", "producer": "Feed", "source_set": "ConsumerInputs"},
            {"name": "Audit", "producer": "Feed", "source_set": "ConsumerInputs"},
        ],
        "publishing_sets": [{"name": "FeedUpdates", "owner": "Feed", "destinations": ["Audit", "FeedToConsumer"]}],
        "fields": [
            {"id": 0xEE000001, "name": "Râte", "type": "float64", "minimum": 0.25, "maximum": 100.0},
            {"id": 0xEE000002, "name": "Count", "type": "uint64"},
        ],
        "messages": [
            {"name": "Quote", "type": 1, "version": 1, "fields": ["Count", "Râte", "Count"]},
            {"name": "Empty", "type": 2, "version": 1, "fields": []},
        ],
    }


def xml_element(name, value):
    """Build a typed XML fixture independently of the production parser."""
    node = ET.Element(name)
    if isinstance(value, dict):
        node.set("type", "table")
        node.extend(xml_element(key, item) for key, item in value.items())
    elif isinstance(value, list):
        node.set("type", "array")
        node.extend(xml_element("item", item) for item in value)
    elif isinstance(value, bool):
        node.set("type", "boolean")
        node.text = "true" if value else "false"
    elif isinstance(value, int):
        node.set("type", "integer")
        node.text = str(value)
    elif isinstance(value, float):
        node.set("type", "float")
        node.text = repr(value)
    elif isinstance(value, str):
        node.text = value
    else:
        raise TypeError(f"Unsupported XML fixture value {value!r}")
    return node


def xml_text(value):
    return ET.tostring(xml_element("configuration", value), encoding="unicode")


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def run(arguments, *, succeeds=True, diagnostic=None):
    command = [str(argument) for argument in arguments]
    result = subprocess.run(command, capture_output=True, text=True, encoding="utf-8", check=False, timeout=15)
    detail = f"{command!r} exited {result.returncode}\n{result.stdout}\n{result.stderr}"
    require((result.returncode == 0) == succeeds, detail)
    if diagnostic:
        require(diagnostic.lower() in result.stderr.lower(), detail)
    return result.stdout


def convert(validator, converter, format_name, source, output, **expectation):
    override = ["--validator", validator] if validator else []
    return run([sys.executable, "-B", converter, *override, format_name, source, output], **expectation)


def check_validation_and_equivalence(validator, converter, registry, yaml, sources, outputs):
    original = configuration()
    source_text = {
        "json": json.dumps(original, ensure_ascii=False, indent=2),
        "xml": xml_text(original),
    }
    if yaml is not None:
        source_text["yaml"] = yaml.safe_dump(original, allow_unicode=True, sort_keys=False)

    expected_session = sources / original["session"]["directory"]
    expected_session.parent.mkdir()
    emitted = []
    for format_name, text in source_text.items():
        source = sources / f"equivalent.{format_name}"
        source.write_text(text, encoding="utf-8")
        output = outputs / f"from-{format_name}.toml"
        convert(validator, converter, format_name, source, output)
        run([validator, "validate", output])
        run([validator, "validate", output, "Setup"])
        require(not expected_session.exists(), "Conversion or validation created a Session")
        emitted.append(output.read_bytes())

    require(all(contents == emitted[0] for contents in emitted), "Equivalent configurations emitted different TOML")
    toml = emitted[0].decode("utf-8")
    require(str(expected_session) in toml, "Relocated TOML lost the original source-relative Session path")

    output = outputs / "from-json.toml"
    run([validator, "validate", output, "MissingCreator"], succeeds=False, diagnostic="MissingCreator")
    bad_toml = sources / "invalid.toml"
    bad_toml.write_text("config_version = [\n", encoding="utf-8")
    run([validator, "validate", bad_toml], succeeds=False)
    require(not expected_session.exists(), "Invalid validation left a Session")

    if registry is not None:
        # The existing example boots a real Session and independently observes
        # its registry through public APIs. It exposes identity and order that
        # static validation alone would not verify.
        run([registry, "init", output])
        require(expected_session.is_dir(), "Creation used the converted TOML's directory as its path base")
        snapshot = run([registry, "inspect", expected_session])
        expected = (
            "FIELD id=3992977409 name=Râte bytes=8",
            "name=Quote fields=3992977410,3992977409,3992977410",
            "name=FeedUpdates owner=2 state=Active topology=",
            "destinations=2,1",
        )
        require(all(marker in snapshot for marker in expected), f"Converted Session changed its catalog\n{snapshot}")

        def session_files():
            return {path.relative_to(expected_session): path.read_bytes()
                    for path in expected_session.rglob("*") if path.is_file()}

        before = session_files()
        run([validator, "validate", output])
        require(session_files() == before, "Validation changed files in an existing Session")


def check_directory_equivalence(validator, converter, yaml, sources, outputs):
    # The default validator discovery must work even with a custom runtime
    # output directory. Start from a successful native configuration.
    source = sources / "directory-control.json"
    output = outputs / "directory-control.toml"
    source.write_text(json.dumps(configuration()), encoding="utf-8")
    convert(None, converter, "json", source, output)
    original = output.read_text(encoding="utf-8")
    for index, directory in enumerate((".", "child/", "parent/.", "parent/..")):
        native = outputs / f"invalid-directory-{index}.toml"
        native.write_text("\n".join(
            f"directory = {json.dumps(directory)}" if line.startswith("directory =") else line
            for line in original.splitlines()
        ) + "\n", encoding="utf-8")
        run([validator, "validate", native], succeeds=False, diagnostic="session.directory")
        document = configuration()
        document["session"]["directory"] = directory
        sources_text = {"json": json.dumps(document), "xml": xml_text(document)}
        if yaml is not None:
            sources_text["yaml"] = yaml.safe_dump(document)
        for kind, content in sources_text.items():
            path = sources / f"invalid-directory-{index}.{kind}"
            target = outputs / f"invalid-directory-{index}-{kind}.toml"
            path.write_text(content, encoding="utf-8")
            convert(validator, converter, kind, path, target, succeeds=False, diagnostic="session.directory")
            require(not target.exists(), f"{kind} published an invalid directory")


def check_rejections(validator, converter, yaml, sources, outputs):
    original = configuration()
    valid_json = json.dumps(original)
    valid_xml = xml_text(original)
    bad_reference = configuration()
    bad_reference["queues"][0]["source_set"] = "MissingSource"
    bad_enum = configuration()
    bad_enum["source_sets"][0]["selection"] = "unrecognized"
    bad_quoted_integer = configuration()
    bad_quoted_integer["config_version"] = "7"
    optional_null = configuration()
    optional_null["session"]["application_version"] = None
    mixed_fields = configuration()
    mixed_fields["messages"][0]["fields"][0] = 2
    oversized_integer = configuration()
    oversized_integer["limits"]["tasks"] = 1 << 63
    bad_float = valid_json.replace('"minimum": 0.25', '"minimum": 1e400')
    cases = [
        ("json-duplicate", "json", valid_json.replace('"config_version": 7', '"config_version": 7, "config_version": 7'), "duplicate"),
        ("json-null", "json", json.dumps(optional_null), None),
        ("json-out-of-range-float", "json", bad_float, None),
        ("json-oversized-integer", "json", json.dumps(oversized_integer), None),
        ("json-mixed-array", "json", json.dumps(mixed_fields), None),
        ("json-quoted-integer", "json", json.dumps(bad_quoted_integer), "config_version"),
        ("json-broken-reference", "json", json.dumps(bad_reference), "MissingSource"),
        ("xml-duplicate", "xml", valid_xml.replace("</config_version>", '</config_version><config_version type="integer">7</config_version>'), "duplicate"),
        ("xml-dtd", "xml", '<!DOCTYPE configuration [<!ENTITY example "data">]>' + valid_xml, None),
        ("xml-extra-attribute", "xml", valid_xml.replace('<name>Conversion', '<name extra="unsupported">Conversion'), None),
        ("xml-mixed-content", "xml", valid_xml.replace('<session type="table">', '<session type="table">unexpected text'), None),
        ("xml-bad-enum", "xml", xml_text(bad_enum), "selection"),
    ]
    if yaml is not None:
        valid_yaml = yaml.safe_dump(original, allow_unicode=True, sort_keys=False)
        cases.extend([
            ("yaml-duplicate", "yaml", "config_version: 7\n" + valid_yaml, "duplicate"),
            ("yaml-anchor", "yaml", valid_yaml.replace("config_version: 7", "config_version: &version 7"), None),
            ("yaml-custom-tag", "yaml", valid_yaml.replace("config_version: 7", "config_version: !custom 7"), None),
            ("yaml-quoted-integer", "yaml", yaml.safe_dump(bad_quoted_integer), "config_version"),
            ("yaml-multiple-documents", "yaml", valid_yaml + "\n---\n" + valid_yaml, None),
            ("yaml-nonscalar-key", "yaml", valid_yaml + "\n? [compound, key]\n: invalid\n", None),
        ])

    original_outputs = set(outputs.iterdir())
    for name, format_name, content, diagnostic in cases:
        source = sources / f"{name}.{format_name}"
        source.write_text(content, encoding="utf-8")
        destination = outputs / f"{name}.toml"
        convert(validator, converter, format_name, source, destination, succeeds=False, diagnostic=diagnostic)
        require(set(outputs.iterdir()) == original_outputs, f"{name} changed the output inventory")


def check_existing_outputs(validator, converter, sources, outputs):
    source = sources / "equivalent.json"
    destination = outputs / "from-json.toml"
    original = destination.read_bytes()
    convert(validator, converter, "json", source, destination, succeeds=False)
    require(destination.read_bytes() == original, "Converter replaced existing output")

    link = outputs / "existing-link.toml"
    link.symlink_to(destination)
    convert(validator, converter, "json", source, link, succeeds=False)
    require(link.is_symlink() and destination.read_bytes() == original, "Converter replaced or opened a symbolic link for writing")

    missing = outputs / "missing-target.toml"
    link = outputs / "broken-link.toml"
    link.symlink_to(missing)
    convert(validator, converter, "json", source, link, succeeds=False)
    require(link.is_symlink() and not missing.exists(), "Converter followed a broken symbolic link")

    original_outputs = set(outputs.iterdir())
    missing_validator = sources / "missing-validator"
    output = outputs / "unvalidated.toml"
    convert(missing_validator, converter, "json", source, output, succeeds=False)
    require(set(outputs.iterdir()) == original_outputs, "Converter left files without native validation")


def check_source_alias(validator, converter, sources, outputs):
    # The native loader resolves a relative Session path from the spelled
    # source file's parent, including when the source file is a symlink.
    alias_parent = sources.parent / "configuration link"
    alias_parent.mkdir()
    alias = alias_parent / "source.json"
    alias.symlink_to(sources / "equivalent.json")
    output = outputs / "from-link.toml"
    convert(validator, converter, "json", alias, output)
    target = alias_parent / configuration()["session"]["directory"]
    require(str(target) in output.read_text(encoding="utf-8"), "Conversion followed the input symlink when resolving its path base")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("validator", type=Path)
    parser.add_argument("converter", type=Path)
    parser.add_argument("--registry", type=Path)
    parser.add_argument("--yaml", action="store_true", help="include PyYAML converter checks")
    arguments = parser.parse_args()
    yaml = None
    if arguments.yaml:
        import yaml

    with tempfile.TemporaryDirectory(prefix="angaria-config-tools-") as temporary:
        workspace = Path(temporary).resolve()
        sources = workspace / "original sources"
        outputs = workspace / "converted outputs"
        sources.mkdir()
        outputs.mkdir()
        validator = arguments.validator.resolve()
        converter = arguments.converter.resolve()
        registry = arguments.registry.resolve() if arguments.registry else None
        check_validation_and_equivalence(validator, converter, registry, yaml, sources, outputs)
        check_directory_equivalence(validator, converter, yaml, sources, outputs)
        check_rejections(validator, converter, yaml, sources, outputs)
        check_existing_outputs(validator, converter, sources, outputs)
        check_source_alias(validator, converter, sources, outputs)


if __name__ == "__main__":
    main()
