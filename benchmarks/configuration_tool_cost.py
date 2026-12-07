"""Measure fresh CLI processes validating and converting one equivalent configuration."""

import argparse
import csv
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import time
from xml.etree import ElementTree


OPERATIONS = ("validate", "json", "xml", "yaml")
ROUNDS = 32


def configuration(directory):
    tasks = [{"name": "Setup"}]
    sources, queues = [], []
    for channel in range(1, 5):
        producer, consumer = f"Feed{channel}", f"Receiver{channel}"
        tasks.extend(({"name": producer}, {"name": consumer}))
        sources.append({"name": f"Input{channel}", "owner": consumer})
        queues.append({"name": f"Quotes{channel}", "producer": producer, "source_set": f"Input{channel}"})
    fields = [{"name": f"Value{index}", "type": "int64", "id": 0xEE000000 + index} for index in range(1, 33)]
    messages = [{"name": f"Quote{index}", "type": index, "version": 1,
                 "fields": [f"Value{index * 4 - offset}" for offset in range(4)]} for index in range(1, 9)]
    return {
        "config_version": 7,
        "session": {"name": "Configuration tools benchmark", "directory": str(directory),
                    "max_log_bytes": 1048576},
        "limits": {"tasks": 9, "source_sets": 4, "queues": 4, "publishing_sets": 0,
                   "memberships_per_set": 1, "fields": 32, "message_schemas": 8,
                   "symbols": 0, "string_pool_bytes": 0},
        "tasks": tasks,
        "source_sets": sources,
        "queues": queues,
        "fields": fields,
        "messages": messages,
    }


def append_xml(element, name, value):
    child = ElementTree.SubElement(element, name)
    if isinstance(value, dict):
        for key, item in value.items():
            append_xml(child, key, item)
    elif isinstance(value, list):
        child.set("type", "array")
        for item in value:
            append_xml(child, "item", item)
    elif isinstance(value, int):
        child.set("type", "integer")
        child.text = str(value)
    else:
        child.text = value


def run(validator, converter, root):
    import yaml

    sys.path.insert(0, str(converter.parent))
    from angaria_convert import emit_table

    session = root / "unused-session"
    document = configuration(session)
    expected = ("\n".join(emit_table(document)) + "\n").encode("utf-8")
    inputs = {format_: root / f"source.{format_}" for format_ in ("toml", "json", "xml", "yaml")}
    inputs["toml"].write_bytes(expected)
    inputs["json"].write_text(json.dumps(document, indent=2) + "\n", encoding="utf-8")
    inputs["yaml"].write_text(yaml.safe_dump(document, sort_keys=False), encoding="utf-8")
    xml = ElementTree.Element("configuration")
    for key, value in document.items():
        append_xml(xml, key, value)
    ElementTree.ElementTree(xml).write(inputs["xml"], encoding="utf-8", xml_declaration=True)

    output = csv.writer(sys.stdout, lineterminator="\n")
    output.writerow(("round", "operation", "elapsed_ns"))
    for round_ in range(0, ROUNDS + 1):
        rotation = round_ % len(OPERATIONS)
        for operation in OPERATIONS[rotation:] + OPERATIONS[:rotation]:
            converted = root / f"{round_}-{operation}.toml"
            if operation == "validate":
                command = [str(validator), "validate", str(inputs["toml"])]
            else:
                command = [sys.executable, "-B", str(converter), "--validator", str(validator),
                           operation, str(inputs[operation]), str(converted)]
            start = time.perf_counter_ns()
            result = subprocess.run(command, stdin=subprocess.DEVNULL, capture_output=True, timeout=15)
            elapsed = time.perf_counter_ns() - start
            if result.returncode:
                raise RuntimeError(f"{operation} exited {result.returncode}: {result.stderr!r}")
            if operation != "validate" and converted.read_bytes() != expected:
                raise RuntimeError(f"{operation} produced different TOML bytes")
            if session.exists():
                raise RuntimeError(f"{operation} created the configured Session")
            if round_:
                output.writerow((round_, operation, elapsed))
                sys.stdout.flush()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("validator", type=Path)
    parser.add_argument("converter", type=Path)
    options = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="angaria-config-benchmark-") as temporary:
        run(options.validator.resolve(), options.converter.resolve(), Path(temporary))


if __name__ == "__main__":
    main()
