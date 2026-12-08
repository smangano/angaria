"""Compare the ELF loadable sections of frozen stock, prior-candidate and refined workers."""
import argparse
from hashlib import sha256
import json
from pathlib import Path
import struct


def image(path):
    data = path.read_bytes()
    if data[:6] != b"\x7fELF\x02\x01":
        raise ValueError(f"{path} is not a little-endian ELF64 executable")
    (_, kind, machine, _, entry, phoff, shoff, _, _, phsize, phnum,
     shsize, shnum, shstrndx) = struct.unpack_from("<16sHHIQQQIHHHHHH", data)
    if kind not in (2, 3) or machine != 183 or shsize != 64 or phsize != 56:
        raise ValueError(f"{path} is not a supported AArch64 executable")
    sections = [struct.unpack_from("<IIQQQQIIQQ", data, shoff + i * shsize) for i in range(shnum)]
    _, _, _, _, names_at, names_len, *_ = sections[shstrndx]
    names = data[names_at:names_at+names_len]
    allocated = {}
    for name_at, section_type, flags, addr, start, size, _, _, align, _ in sections:
        if not flags & 2:
            continue
        name = names[name_at:names.index(0, name_at)].decode()
        item = dict(address=addr, size=size, type=section_type, flags=flags, alignment=align)
        if section_type != 8:
            if start + size > len(data):
                raise ValueError("Truncated ELF section")
            item["sha256"] = sha256(data[start:start+size]).hexdigest()
        if name in allocated:
            raise ValueError("Duplicate loadable section name")
        allocated[name] = item
    segments = [struct.unpack_from("<IIQQQQQQ", data, phoff+i*phsize) for i in range(phnum)]
    if ".text" not in allocated:
        raise ValueError("Missing executable text section")
    return dict(sha256=sha256(data).hexdigest(), entry=entry, allocated=allocated,
                load_headers=[list(s) for s in segments if s[0] == 1])


def compare(left, right):
    names = left["allocated"].keys() | right["allocated"].keys()
    mismatches = sorted(n for n in names if left["allocated"].get(n) != right["allocated"].get(n))
    return dict(identical_elf=left["sha256"]==right["sha256"], mismatched_allocated_sections=mismatches,
                identical_load_headers=left["load_headers"]==right["load_headers"],
                identical_entry=left["entry"]==right["entry"])


def derive(root):
    data = {}
    for worker in ("angaria_progress_ops", "angaria_loss_comparison"):
        arms = {k:image(root/builds/arm/worker) for k, builds, arm in (
            ("previous_stock","historical","baseline"), ("previous_native","historical","candidate"),
            ("stock","builds","baseline"), ("refined","builds","candidate"))}
        data[worker] = dict(arms=arms, stock_rebuild=compare(arms["previous_stock"], arms["stock"]),
                            native_vs_refined=compare(arms["previous_native"], arms["refined"]))
    return data


if __name__ == "__main__":
    cli=argparse.ArgumentParser(description=__doc__)
    cli.add_argument("root", type=Path)
    cli.add_argument("output", type=Path)
    cli.add_argument("--verify", action="store_true")
    args=cli.parse_args()
    result=derive(args.root)
    if args.verify:
        if result != json.loads(args.output.read_text()):
            raise ValueError("ELF results differ from frozen executable contents")
    else:
        args.output.write_text(json.dumps(result,sort_keys=True,indent=2)+"\n")
    for name, values in result.items():
        print(name, "stock rebuild", values["stock_rebuild"], "native vs refined", values["native_vs_refined"])
