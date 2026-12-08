"""Verify fresh Mac timings and compare all Mach-O instructions and symbol offsets for the refinement."""

import argparse
from collections import defaultdict
import hashlib
import os
from pathlib import Path
import struct
import sys
import tempfile

root = Path(os.environ["ANGARIA_STUDY_REFERENCE"])
study = root / "benchmarks/results/required-progress-publication"
sys.path.insert(0, str(study))
import none_control as control
import transport as tr
import render_transport

SOURCE_SHA256 = {
    "recorded_progress.cpp": "834418bb073598a351fdd80fcbe19f03781e62c38d1a21c68dd282ae1a58c26a",
    "byte_operations.h": "9018b6656007f96f838e9e352a07b2df92d411097699f2d01d9895934ef8ec43",
    "inline-native.patch": "493c62c46b1ef432c4c6d6967398c21478a8fc410c58e43205bda2a94ed4942c",
}


def digest(data):
    return hashlib.sha256(data).hexdigest()


def image(path):
    data = path.read_bytes()
    magic, cpu, _, _, commands, *_ = struct.unpack_from("<8I", data)
    tr.require((magic, cpu) == (0xFEEDFACF, 0x100000C), "Expected little-endian AArch64 Mach-O")
    offset = 32
    sections = []
    texts = {}
    for _ in range(commands):
        cmd, size = struct.unpack_from("<II", data, offset)
        if cmd == 0x19:
            n = struct.unpack_from("<I", data, offset + 64)[0]
            for i in range(n):
                name, segment, address, length, start, *_ = struct.unpack_from(
                    "<16s16s2Q8I", data, offset + 72 + 80 * i
                )
                key = segment.rstrip(b"\0").decode() + "," + name.rstrip(b"\0").decode()
                sections.append(key)
                if segment.rstrip(b"\0") == b"__TEXT":
                    section = data[start : start + length]
                    tr.require(len(section) == length, "Truncated section")
                    texts[key] = dict(
                        address=address, offset=start, bytes=length, sha256=digest(section)
                    )
        if cmd == 2:
            table, count, strings, string_bytes = struct.unpack_from("<4I", data, offset + 8)
        offset += size
    names = data[strings : strings + string_bytes]
    bounds = texts["__TEXT,__text"]
    bodies = defaultdict(list)
    for n in range(count):
        name, kind, section, _, address = struct.unpack_from("<IBBHQ", data, table + 16 * n)
        if (
            kind & 0xE0
            or kind & 0xE != 0xE
            or section == 0
            or sections[section - 1] != "__TEXT,__text"
        ):
            continue
        symbol = names[name : names.index(b"\0", name)].decode()
        bodies[address].append(symbol)
    by_symbol = {}
    addresses = sorted(bodies)
    for i, address in enumerate(addresses):
        end = addresses[i + 1] if i + 1 < len(addresses) else bounds["address"] + bounds["bytes"]
        start = bounds["offset"] + address - bounds["address"]
        for symbol in bodies[address]:
            by_symbol[symbol] = dict(
                address=address,
                bytes=end - address,
                sha256=digest(data[start : start + end - address]),
            )
    return dict(file_sha256=digest(data), sections=texts), by_symbol


def compare(base, cand, key):
    a, labels_a = image(base / key)
    b, labels_b = image(cand / key)
    body = "__TEXT,__text"
    common = sorted(labels_a.keys() & labels_b.keys())
    changed = [k for k in common if labels_a[k]["sha256"] != labels_b[k]["sha256"]]
    relocated = [k for k in common if labels_a[k]["address"] != labels_b[k]["address"]]
    return dict(
        left=a,
        right=b,
        binary_equal=a["file_sha256"] == b["file_sha256"],
        text_layout_and_bytes_equal=a["sections"][body] == b["sections"][body],
        instruction_bytes_equal=a["sections"][body]["sha256"] == b["sections"][body]["sha256"],
        shared_text_labels=len(common),
        changed_body_spans=len(changed),
        relocated_labels=len(relocated),
        changed_labels_examples=changed[:12],
        labels_only_left=sorted(labels_a.keys() - labels_b.keys())[:12],
        labels_only_right=sorted(labels_b.keys() - labels_a.keys())[:12],
    )


def layouts(raw):
    a, b = (raw / "builds" / arm for arm in ("original", "candidate"))
    return {
        key: dict(
            matched_rebuild=compare(a, b, key), prior_location=compare(raw / "measured", a, key)
        )
        for key in ("angaria_loss_comparison", "recorded_progress.cpp.o")
    }


def verify(raw, out):
    out.mkdir(exist_ok=True, parents=True)
    layout = layouts(raw)
    tr.require(
        tr.read(study / "none-control.json")["binary_sha256"]["candidate"]
        == layout["angaria_loss_comparison"]["prior_location"]["left"]["file_sha256"],
        "Earlier experiment executable differs",
    )
    for name, sha in SOURCE_SHA256.items():
        tr.require(tr.loss.sha256(raw / "sources" / name) == sha, "Unqualified source or patch")
    for artifact, comparison in layout.items():
        tr.require(
            all(
                arm["binary_equal"]
                and arm["instruction_bytes_equal"]
                and arm["relocated_labels"] == arm["changed_body_spans"] == 0
                for arm in comparison.values()
            ),
            "Mach-O equivalence differs: " + artifact,
        )
    source_names = ("recorded_progress.cpp", "byte_operations.h")
    for name in source_names:
        tr.require(
            (raw / "sources" / name).read_bytes() == (raw / "builds/candidate" / name).read_bytes(),
            "Frozen source differs from measured refinement",
        )
    tr.verify(raw / "transport")
    metrics = render_transport.aggregate(raw / "transport")
    with tempfile.TemporaryDirectory() as temp:
        file = Path(temp) / "none.json"
        control.verify(raw / "none", file)
        none = tr.read(file)
    for arm, info in tr.read(raw / "transport/manifest.json")["builds"].items():
        binary = raw / "builds" / arm / "angaria_loss_comparison"
        tr.require(
            tr.loss.sha256(binary) == info["binary_sha256"] == none["binary_sha256"][arm],
            "Mismatched experiment arms",
        )
    tr.write(
        out / "mac-inline.json",
        dict(
            source_sha256=SOURCE_SHA256,
            codegen=layout,
            required_transport=metrics,
            none_control=none,
        ),
    )
    # Include the final arm's matched saturated results and control for direct operational interpretation.
    import matplotlib

    matplotlib.use("Agg")
    import matplotlib.pyplot as plt

    fig, axes = plt.subplots(1, 2, figsize=(9.3, 4.05))
    fig.subplots_adjust(top=0.75, left=0.17, right=0.97, bottom=0.16, wspace=0.20)
    for ax, (label, field, metric, scaled) in zip(
        axes,
        (
            (
                "Completed throughput (kmsg/s)",
                "completed_per_s",
                "pair_throughput_per_second",
                1000,
            ),
            ("Delivery p99 (µs)", "delivery_p99_us", "delivery_p99_ns", 1),
        ),
    ):
        for y, cell, color in (
            (2, "fixed-saturated", "#176DB2"),
            (1, "mixed-saturated", "#176DB2"),
            (0, "none", "#15735E"),
        ):
            if cell == "none":
                x = [
                    none["cohorts"]["ab"]["metrics"][metric]["median"][arm] / 1000
                    for arm in tr.ARMS
                ]
            else:
                x = [metrics[cell][field][arm] / scaled for arm in tr.ARMS]
            ax.plot(x, [y, y], lw=2, color=color)
            ax.scatter(x[0], y, s=76, facecolor="white", edgecolor=color, lw=1.5, zorder=3)
            ax.scatter(x[1], y, s=25, color=color, zorder=4)
        ax.set_title(label, fontsize=11)
        ax.set_ylim(-0.5, 2.5)
        ax.set_yticks(
            [0, 1, 2],
            ["None · 64 B", "Required · mixed", "Required · 64 B"] if ax is axes[0] else [],
        )
        ax.set_xlim(0, ax.get_xlim()[1] * 1.05)
        ax.spines[["left", "right", "top"]].set_visible(False)
        ax.tick_params(axis="y", length=0)
        ax.grid(axis="x", alpha=0.2)
    fig.suptitle(
        "Mac Studio · final native-width encoder at saturation",
        x=0.025,
        ha="left",
        fontweight="bold",
        fontsize=15,
    )
    fig.text(
        0.025,
        0.87,
        "Open circles show stock. Filled circles show the final encoder. Points are medians across independent runs.",
        fontsize=9,
    )
    fig.text(
        0.025,
        0.04,
        "Required uses six pairs at 65,536 messages per run. None uses eight pairs at 131,072 messages per run.",
        fontsize=9,
    )
    fig.savefig(out / "mac-inline.png", dpi=160)
    plt.close(fig)


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("action", choices=["layout", "verify"])
    cli.add_argument("raw", type=Path)
    cli.add_argument("output", type=Path)
    args = cli.parse_args()
    if args.action == "layout":
        tr.write(args.output, layouts(args.raw))
    else:
        verify(args.raw, args.output)
