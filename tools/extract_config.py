#!/usr/bin/env python3
"""Saves DJI's signed config from update files, named the way the mod reads it, and prints its versions for spoof.c.

Takes folders, .cfg.sig files, ZIPs, and packages with everything in one uncompressed file:
python3 tools/extract_config.py ~/Downloads/zv300-01.00.1500

The configs are DJI's files: do not commit or publish them.

SPDX-License-Identifier: AGPL-3.0-or-later
"""

import argparse
import mmap
import pathlib
import re
import struct
import sys
import zipfile

MAGIC = b"IM*H"
MAX_CONFIG = 16384 - 1  # VS_FILE_MAX in src/responder.h
CENTER = b"2805"  # the goggles' own module
MODELS = {"zv300": "N3", "zv902": "G3"}


def find(pattern, text):
    match = re.search(pattern, text)
    return match[1].decode() if match else None


def find_configs(data):
    """Yields every whole config in data: a container that gives its own size, with the versions as readable XML."""
    at = data.find(MAGIC)
    while at >= 0:
        head = data[at:at + 0x20]
        if len(head) == 0x20:
            size, header, signature, content = struct.unpack_from("<I4xIII", head, 8)
            if header + signature + content == size <= min(MAX_CONFIG, len(data) - at):
                config = data[at:at + size]
                product = find(rb'<device id="(zv\d{3})"', config)
                release = find(rb'<firmware formal="(\d\d\.\d\d\.\d{4})"', config)
                module = find(rb'<module id="%s" version="(\d\d\.\d\d\.\d\d\.\d\d)"' % CENTER, config)
                if product and release and module:
                    yield product, release, module, config
        at = data.find(MAGIC, at + 1)


def read_configs(path):
    if path.is_dir():
        for file in sorted(path.rglob("*")):
            if file.is_file() and not file.is_symlink():
                yield from read_configs(file)
    elif zipfile.is_zipfile(path):
        with zipfile.ZipFile(path) as package:
            for member in package.infolist():
                if member.file_size <= MAX_CONFIG:
                    yield from find_configs(package.read(member))
    elif path.stat().st_size:
        with open(path, "rb") as f, mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as data:
            yield from find_configs(data)


def main():
    parser = argparse.ArgumentParser(description="Save DJI's signed config from update files.")
    parser.add_argument("files", nargs="+", type=pathlib.Path, help="folder or file of an update")
    parser.add_argument("--out", type=pathlib.Path, default="out/configs", help="folder to save to (%(default)s)")
    args = parser.parse_args()
    saved = {}
    for path in args.files:
        if not path.exists():
            sys.exit(f"{path} does not exist")
        for product, release, module, config in read_configs(path):
            if saved.setdefault((product, release), config) != config:
                sys.exit(f"found two different configs of {product} {release}")
            target = args.out / product / f"{release}.cfg.sig"
            if target.exists() and target.read_bytes() == config:
                print(f"{target} is already there")
            else:
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_bytes(config)
                print(f"saved {target}")
            numbers = [", ".join(str(int(n)) for n in version.split(".")) for version in (release, module)]
            print(f"  module {module}, for {MODELS.get(product, product)}[] in src/spoof.c:")
            print(f'  {{ "Reporting {release} to apps", {{ {numbers[0]} }}, {{ {numbers[1]} }} }},')
    if not saved:
        sys.exit("no config found")


if __name__ == "__main__":
    main()
