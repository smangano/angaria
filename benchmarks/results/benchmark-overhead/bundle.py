"""Bundle per-attempt files for the archive and verify each member on extraction."""

import argparse
from hashlib import sha256
import io
import json
from pathlib import Path, PurePosixPath
import tarfile


def copy_and_hash(source, destination=None):
    digest = sha256()
    size = 0
    for block in iter(lambda: source.read(1024 * 1024), b""):
        digest.update(block)
        size += len(block)
        if destination is not None:
            destination.write(block)
    return {"bytes": size, "sha256": digest.hexdigest()}


def pack(source, target):
    entries = {}
    with tarfile.open(target, "x:gz", compresslevel=1) as archive:
        for path in sorted(source.rglob("*")):
            if path.is_symlink() or not (path.is_dir() or path.is_file()):
                raise ValueError(f"Unexpected evidence at {path}")
            if path.is_dir():
                continue
            name = path.relative_to(source).as_posix()
            if name == "members.json":
                raise ValueError(f"Reserved name {name} in evidence")
            with path.open("rb") as stream:
                entries[name] = copy_and_hash(stream)
            archive.add(path, arcname=name, recursive=False)
        if not entries:
            raise ValueError("Cannot bundle an empty evidence directory")
        data = json.dumps(entries, sort_keys=True).encode()
        info = tarfile.TarInfo("members.json")
        info.size = len(data)
        archive.addfile(info, io.BytesIO(data))
    return len(entries)


def unpack(source, target):
    # Extract only regular files beneath a fresh directory. Stream once so
    # verifying a large gzip archive takes time proportional to its size.
    target.mkdir()
    observed = {}
    expected = None
    with tarfile.open(source, "r|gz") as archive:
        for member in archive:
            name = member.name
            relative = PurePosixPath(name)
            if (not member.isfile() or not relative.parts or relative.is_absolute()
                    or ".." in relative.parts or relative.as_posix() != name):
                raise ValueError(f"Invalid evidence member {name!r}")
            with archive.extractfile(member) as stream:
                if name == "members.json":
                    if expected is not None:
                        raise ValueError("Duplicate member ledger")
                    expected = json.load(stream)
                else:
                    destination = target / name
                    destination.parent.mkdir(parents=True, exist_ok=True)
                    with destination.open("xb") as output:
                        observed[name] = copy_and_hash(stream, output)
    if not observed or observed != expected:
        raise ValueError(f"Evidence inventory or member SHA-256 differs for {source}")
    return len(observed)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("pack", "unpack"))
    parser.add_argument("source", type=Path)
    parser.add_argument("target", type=Path)
    args = parser.parse_args()
    count = (pack if args.action == "pack" else unpack)(args.source, args.target)
    print(f"{args.action}: {count:,} files in {args.target}")
