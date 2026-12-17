"""Verify a file-level shuffle backup without opening the source for writes."""

import argparse
import hashlib
import json
import os
from pathlib import Path


def fingerprint(path):
    before = path.stat()
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    after = path.stat()
    if (before.st_size, before.st_mtime_ns) != (after.st_size, after.st_mtime_ns):
        raise RuntimeError(f"File changed during verification: {path}")
    return before.st_size, digest.hexdigest(), before.st_mtime_ns


def inventory(root):
    def fail(error):
        raise error

    directories, files = [], []
    if not root.is_dir():
        raise RuntimeError(f"Missing directory: {root}")
    for directory, children, names in os.walk(root, onerror=fail):
        parent = Path(directory)
        for name in children + names:
            path = parent / name
            attrs = getattr(path.lstat(), "st_file_attributes", 0)
            if attrs & 0x400 or path.is_symlink():
                raise RuntimeError(f"Reparse point in inventory: {path}")
        directories.extend((parent / name).relative_to(root).as_posix() for name in children)
        files.extend((parent / name).relative_to(root).as_posix() for name in names)
    return sorted(directories), sorted(files)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("backup", type=Path)
    parser.add_argument("manifest", type=Path)
    args = parser.parse_args()
    source, backup, manifest = (p.resolve() for p in (args.source, args.backup, args.manifest))
    if source == backup or manifest == source or source in manifest.parents or backup in manifest.parents:
        raise RuntimeError("Place the verification manifest outside both trees")

    directories, names = inventory(source)
    copied_dirs, copied_names = inventory(backup)
    if (directories, names) != (copied_dirs, copied_names):
        raise RuntimeError("Directory and file inventories differ")
    records = []
    for name in names:
        size, digest, modified = fingerprint(source / name)
        copied_size, copied_digest, copied_modified = fingerprint(backup / name)
        if (size, digest) != (copied_size, copied_digest):
            raise RuntimeError(f"Backup content differs: {name}")
        records.append({"path": name, "bytes": size, "sha256": digest,
                        "source_mtime_ns": modified, "backup_mtime_ns": copied_modified})
    if inventory(source) != (directories, names):
        raise RuntimeError("Source inventory changed during verification")
    result = {"directories": directories, "files": records,
              "total_bytes": sum(item["bytes"] for item in records)}
    with manifest.open("x", encoding="utf-8") as stream:
        json.dump(result, stream, indent=2, ensure_ascii=False)
        stream.write("\n")
    print(f"Verified {len(records)} files, {len(directories)} directories, {result['total_bytes']} bytes")
    print("SHA-256 matched for every file")


if __name__ == "__main__":
    main()
