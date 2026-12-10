#!/usr/bin/env python3
"""Explicit offline import/audit of pinned optional PNG runtime sources.

Normal configure/build never invokes this tool or downloads dependencies.
"""

import argparse
import hashlib
import json
from pathlib import Path
import tarfile

ROOT = Path(__file__).resolve().parents[1]
PINS = {
    "libpng": (
        "1.6.59",
        "d80dd2a38a37f803cb9b6ac7b14bd6e74ddc3b654780a8380bdf93523fdb4389",
        "https://download.sourceforge.net/libpng/libpng-1.6.59.tar.xz",
        "LICENSE AUTHORS README png.c pngerror.c pngget.c pngmem.c pngpread.c pngread.c "
        "pngrio.c pngrtran.c pngrutil.c pngset.c pngtrans.c pngwio.c pngwrite.c pngwtran.c "
        "pngwutil.c png.h pngconf.h pngdebug.h pnginfo.h pngpriv.h pngstruct.h "
        "scripts/pnglibconf.h.prebuilt",
    ),
    "zlib": (
        "1.3.2",
        "d7a0654783a4da529d1bb793b7ad9c3318020af77667bcae35f95d0e42a792f3",
        "https://zlib.net/zlib-1.3.2.tar.xz",
        "LICENSE README adler32.c crc32.c deflate.c inffast.c "
        "inflate.c inftrees.c trees.c zutil.c zlib.h zconf.h crc32.h deflate.h "
        "inffast.h inffixed.h inflate.h inftrees.h trees.h zutil.h",
    ),
}


def digest(data):
    return hashlib.sha256(data).hexdigest()


def audit():
    for name, (version, archive_hash, url, selected) in PINS.items():
        root = ROOT / "dependencies/png" / name
        manifest = json.loads((root / "manifest.json").read_text())
        if (manifest["version"], manifest["archiveSha256"], manifest["url"]) != (
            version,
            archive_hash,
            url,
        ):
            raise ValueError(f"{name}: pin mismatch")
        expected = set(selected.split())
        actual = {
            p.relative_to(root).as_posix() for p in root.rglob("*") if p.is_file() or p.is_symlink()
        }
        if set(manifest["files"]) != expected or actual != expected | {"manifest.json"}:
            raise ValueError(f"{name}: file inventory mismatch")
        for path, sha in manifest["files"].items():
            file = root / path
            if file.is_symlink() or digest(file.read_bytes()) != sha:
                raise ValueError(f"{name}: upstream bytes changed: {path}")
        print(f"PASS pinned {name} {version}: {len(expected)} unmodified source/license files")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--audit", action="store_true")
    parser.add_argument("--libpng-archive", type=Path)
    parser.add_argument("--zlib-archive", type=Path)
    args = parser.parse_args()
    if args.audit:
        if args.libpng_archive or args.zlib_archive:
            parser.error("--audit does not import archives")
        audit()
        return
    if not args.libpng_archive or not args.zlib_archive:
        parser.error("both verified local archives are required for explicit import")
    # Validate both inputs and destinations before creating anything. Never erase
    # or replace an existing dependency tree, including a symlink.
    staged = []
    for name, (version, archive_hash, url, selected) in PINS.items():
        destination = ROOT / "dependencies/png" / name
        if destination.exists() or destination.is_symlink():
            raise ValueError(f"{destination} already exists; audit it instead")
        data = getattr(args, name + "_archive").read_bytes()
        if digest(data) != archive_hash:
            raise ValueError(f"{name}: archive hash mismatch")
        with tarfile.open(getattr(args, name + "_archive"), mode="r:xz") as archive:
            members = archive.getmembers()
            if len({m.name for m in members}) != len(members):
                raise ValueError(f"{name}: duplicate archive names")
            files = {}
            for path in selected.split():
                member = archive.getmember(f"{name}-{version}/{path}")
                if not member.isfile() or member.size > 4 * 1024 * 1024:
                    raise ValueError(f"{name}: invalid selected file {path}")
                files[path] = archive.extractfile(member).read()
        staged.append((destination, version, archive_hash, url, files))
    for destination, version, archive_hash, url, files in staged:
        destination.mkdir(parents=True)
        for path, data in files.items():
            file = destination / path
            file.parent.mkdir(parents=True, exist_ok=True)
            file.write_bytes(data)
        (destination / "manifest.json").write_text(
            json.dumps(
                {
                    "version": version,
                    "archiveSha256": archive_hash,
                    "url": url,
                    "files": {path: digest(data) for path, data in sorted(files.items())},
                },
                indent=2,
            )
            + "\n"
        )
    audit()


if __name__ == "__main__":
    main()
