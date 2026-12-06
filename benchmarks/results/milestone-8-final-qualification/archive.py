"""Seal, verify, or restore the raw Milestone 8 qualification evidence."""

import argparse
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import tempfile


FORMAT = "angaria-m8-final-qualification-archive-v1"
RAW_PATH = "benchmarks/results/milestone-8-final-qualification/raw"
INDEX_FILES = {"archive.json", "SHA256SUMS"}
BLOCK_SIZE = 1024 * 1024


def identity(path):
    digest = hashlib.sha256()
    size = 0
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(BLOCK_SIZE), b""):
            digest.update(block)
            size += len(block)
    return size, digest.hexdigest()


def file_names(root):
    if root.is_symlink() or not root.is_dir():
        raise ValueError(f"Expected a regular directory at {root}")
    names = set()
    for path in root.rglob("*"):
        if path.is_symlink() or not (path.is_dir() or path.is_file()):
            raise ValueError(f"Unexpected evidence path {path}")
        if path.is_file():
            names.add(path.relative_to(root).as_posix())
    return names


def valid_name(name):
    relative = PurePosixPath(name)
    return (bool(relative.parts) and relative.as_posix() == name
            and not relative.is_absolute() and ".." not in relative.parts
            and not any(character in name for character in ("\\", "\n", "\r")))


def checksum_text(entries):
    return "".join(f'{entry["sha256"]}  {entry["archive_path"]}\n' for entry in entries)


def write_new(path, text):
    content = text.encode("utf-8")
    with path.open("xb") as stream:
        stream.write(content)
    return hashlib.sha256(content).hexdigest()


def seal(source, archive, catalog):
    if archive.resolve().is_relative_to(source.resolve()):
        raise ValueError("The archive must be outside the evidence directory")
    if catalog.resolve().is_relative_to(source.resolve()) or catalog.resolve().is_relative_to(archive.resolve()):
        raise ValueError("The local catalog must be outside both evidence directories")
    if catalog.exists() or catalog.is_symlink():
        raise FileExistsError(f"Catalog already exists at {catalog}")

    inventory = file_names(source)
    if not inventory or inventory & INDEX_FILES or not all(valid_name(name) for name in inventory):
        raise ValueError("Evidence contains no payloads or includes reserved or invalid paths")
    names = sorted(inventory)

    entries = []
    for name in names:
        size, digest = identity(source / name)
        entries.append(dict(path=f"{RAW_PATH}/{name}", archive_path=name, bytes=size, sha256=digest))

    archive.mkdir()
    for name in names:
        target = archive / name
        target.parent.mkdir(parents=True, exist_ok=True)
        with (source / name).open("rb") as original, target.open("xb") as copy:
            shutil.copyfileobj(original, copy, length=BLOCK_SIZE)

    checksums_sha256 = write_new(archive / "SHA256SUMS", checksum_text(entries))
    index = dict(archive_id=archive.name, format=FORMAT, files=entries, checksums_sha256=checksums_sha256)
    index["archive_index_sha256"] = write_new(archive / "archive.json", json.dumps(index, indent=2, sort_keys=True) + "\n")
    write_new(catalog, json.dumps(index, indent=2, sort_keys=True) + "\n")
    print(f"Sealed {len(entries):,} payloads in {archive.name}")


def read_index(archive, catalog):
    index = json.loads(catalog.read_text(encoding="utf-8"))
    if index["format"] != FORMAT or index["archive_id"] != archive.name:
        raise ValueError("The catalog does not identify this archive and format")

    entries = index["files"]
    names = set()
    for entry in entries:
        name = entry["archive_path"]
        if (not valid_name(name) or name in INDEX_FILES or name in names
                or entry["path"] != f"{RAW_PATH}/{name}" or type(entry["bytes"]) is not int
                or entry["bytes"] < 0 or not re.fullmatch(r"[0-9a-f]{64}", entry["sha256"])):
            raise ValueError(f"Invalid catalog entry {entry}")
        names.add(name)

    observed = file_names(archive)
    expected = names | INDEX_FILES
    if not names or observed != expected:
        raise ValueError(f"Archive inventory differs. Missing {sorted(expected - observed)}, "
                         f"unexpected {sorted(observed - expected)}")

    expected_index_hash = index.pop("archive_index_sha256")
    archived_index = (archive / "archive.json").read_bytes()
    if hashlib.sha256(archived_index).hexdigest() != expected_index_hash or json.loads(archived_index) != index:
        raise ValueError("Archive index differs from the catalog")

    checksums = (archive / "SHA256SUMS").read_bytes()
    if (hashlib.sha256(checksums).hexdigest() != index["checksums_sha256"]
            or checksums != checksum_text(entries).encode("utf-8")):
        raise ValueError("Archive checksum ledger differs from the catalog")

    return entries


def require_identity(path, entry):
    if path.is_symlink() or not path.is_file() or identity(path) != (entry["bytes"], entry["sha256"]):
        raise ValueError(f"Size or SHA-256 differs for {entry['archive_path']} at {path}")


def verify(archive, catalog):
    entries = read_index(archive, catalog)
    for entry in entries:
        require_identity(archive / entry["archive_path"], entry)
    size = sum(entry["bytes"] for entry in entries)
    print(f"Verified {len(entries):,} archived payloads, {size:,} bytes, and both index files")


def restore(archive, catalog):
    entries = read_index(archive, catalog)
    checkout = Path(__file__).resolve().parents[3]
    for entry in entries:
        target = checkout / entry["path"]
        if target.resolve() != target:
            raise ValueError(f"Refusing to restore through a symbolic link at {target}")
        if target.exists():
            require_identity(target, entry)
            continue

        target.parent.mkdir(exist_ok=True, parents=True)
        staged = None
        try:
            with tempfile.NamedTemporaryFile(dir=target.parent, prefix=".archive-restore-", delete=False) as copy:
                staged = Path(copy.name)
                with (archive / entry["archive_path"]).open("rb") as source:
                    shutil.copyfileobj(source, copy, length=BLOCK_SIZE)
            require_identity(staged, entry)
            os.link(staged, target)
        finally:
            if staged is not None:
                staged.unlink(missing_ok=True)
    print(f"Restored or verified {len(entries):,} payloads under {RAW_PATH}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="operation", required=True)
    for operation in ("seal", "verify", "restore"):
        command = commands.add_parser(operation)
        if operation == "seal":
            command.add_argument("source", type=Path)
        command.add_argument("archive", type=Path)
        command.add_argument("catalog", type=Path)

    args = parser.parse_args()
    try:
        if args.operation == "seal":
            seal(args.source, args.archive, args.catalog)
        elif args.operation == "verify":
            verify(args.archive, args.catalog)
        else:
            restore(args.archive, args.catalog)
    except (OSError, ValueError, KeyError, TypeError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
