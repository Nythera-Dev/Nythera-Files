"""Embed the published AUR version, or the version provided by packaging."""

import json
from pathlib import Path
import re
import sys
from urllib.request import urlopen


PACKAGE = "nythera-files-git"
OFFLINE_VERSION = "0.2.0-1"
VERSION_PATTERN = r"(?:[0-9]+:)?[A-Za-z0-9_.+~]+-[0-9]+(?:\.[0-9]+)?"


def published_version():
    try:
        with urlopen(f"https://aur.archlinux.org/rpc/v5/info/{PACKAGE}", timeout=3) as response:
            records = json.load(response)["results"]
        for record in records:
            if record["Name"] == PACKAGE and re.fullmatch(VERSION_PATTERN, record["Version"]):
                return record["Version"]
    except (OSError, ValueError, KeyError, TypeError):
        pass
    return None


def main():
    output = Path(sys.argv[1])
    old_header = output.read_text() if output.is_file() else ""
    package_version = sys.argv[2]
    if not package_version:
        package_version = published_version()
        if package_version is None:
            # Keep the last embedded version when rebuilding offline.
            if old_header:
                return
            package_version = OFFLINE_VERSION
    if not re.fullmatch(VERSION_PATTERN, package_version):
        sys.exit(f"Invalid About package version: {package_version!r}")

    header = f'#define NYTHERA_ABOUT_PACKAGE_VERSION "{package_version}"\n'
    if header != old_header:
        output.write_text(header)


if __name__ == "__main__":
    main()
