#!/usr/bin/env python3
"""Stage a reader archive and its unsigned manifest. Does not publish or sign."""
from argparse import ArgumentParser
import hashlib
import json
from pathlib import Path
import re
import tarfile
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[1]
VERSION = r"(?:0|[1-9][0-9]{0,5})(?:\.(?:0|[1-9][0-9]{0,5})){2}(?:-beta\.(?:0|[1-9][0-9]{0,5}))?"
parser = ArgumentParser(description=__doc__)
parser.add_argument("output", type=Path, help="empty staging directory")
parser.add_argument("--firmware", action="append", required=True)
args = parser.parse_args()
if len(args.firmware) > 16 or any(not re.fullmatch(r"[0-9]+(?:\.[0-9]+){2,4}", f) for f in args.firmware):
    parser.error("invalid firmware allowlist")
ext = ROOT / "extensions/kindlemanga"
runtime = ROOT / "build/dist"
version = ET.parse(ext / "config.xml").findtext("information/version")
if version is None or not re.fullmatch(VERSION, version):
    parser.error("reader config has no supported release version")
args.output.mkdir(parents=True, exist_ok=True)
if any(args.output.iterdir()):
    parser.error("output directory must be empty")
files = [(ext / name, name) for name in ("config.xml", "menu.json", "start.sh")]
if not runtime.is_dir():
    parser.error("build the reader and bundle the online service first")
files += [(runtime, "runtime")]
files += [(file, "runtime/" + file.relative_to(runtime).as_posix()) for file in sorted(runtime.rglob("*"))]
if len(files) > 8192:
    parser.error("package has too many files")
prefix = f"kindle-manga-reader-v{version}-kpw4-armv7hf"
asset = args.output / f"{prefix}.tar.gz"
tmp = args.output / ".package-building"
payload = 0
seen = set()
try:
    with tarfile.open(tmp, "w:gz", format=tarfile.GNU_FORMAT) as tar:
        for file, name in files:
            if len(name) > 240 or not re.fullmatch(r"[A-Za-z0-9._/-]+", name):
                parser.error(f"unsupported archive name: {name}")
            if file.is_symlink() or not (file.is_file() or file.is_dir()) or name.lower() in seen:
                parser.error(f"unsafe or duplicate package member: {name}")
            seen.add(name.lower())
            info = tar.gettarinfo(str(file), name)
            info.uid = info.gid = info.mtime = 0
            info.uname = info.gname = ""
            info.mode = 0o755 if info.isdir() or info.mode & 0o111 else 0o644
            if info.isreg():
                payload += info.size
                if payload > 320 << 20:
                    parser.error("unpacked package exceeds installer limit")
                with file.open("rb") as stream:
                    tar.addfile(info, stream)
            elif info.isdir():
                tar.addfile(info)
            else:
                parser.error(f"unsupported archive type: {name}")
    size = tmp.stat().st_size
    if size > 128 << 20:
        parser.error("package exceeds installer download limit")
    with tmp.open("rb") as f:
        digest = hashlib.file_digest(f, "sha256").hexdigest()
    manifest = {"schema": 1, "package": "kindle-manga-reader", "version": version,
                "channel": "beta" if "-beta." in version else "stable", "release_tag": "v" + version,
                "target": "kpw4-armv7hf", "firmware_allowlist": list(dict.fromkeys(args.firmware)),
                "asset": {"name": asset.name, "bytes": size, "unpacked_bytes": payload, "sha256": digest}}
    tmp.replace(asset)
    (args.output / f"{prefix}.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
finally:
    tmp.unlink(missing_ok=True)
