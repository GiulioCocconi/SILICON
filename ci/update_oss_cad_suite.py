#!/usr/bin/env python3
"""Update the OSS CAD Suite release pin and create a signed Git commit."""

import argparse
import json
from pathlib import Path
import re
import subprocess
import sys
from urllib.error import HTTPError
from urllib.parse import quote
from urllib.request import Request, urlopen


ROOT = Path(__file__).resolve().parent.parent
CMAKE = ROOT / "CMakeLists.txt"
REPOSITORY = "GiulioCocconi/silicon-oss-cad-suite"
PIN = re.compile(
    r'^[ \t]*set\([ \t]*SILICON_OSS_CAD_SUITE_VERSION[ \t]+"([^"\r\n]+)"[ \t]*\)',
    re.MULTILINE,
)


def resolve_release(version: str) -> str:
    endpoint = "latest" if version == "latest" else f"tags/{quote(version, safe='')}"
    request = Request(
        f"https://api.github.com/repos/{REPOSITORY}/releases/{endpoint}",
        headers={"Accept": "application/vnd.github+json"},
    )
    try:
        with urlopen(request, timeout=30) as response:
            release = json.load(response)
    except HTTPError as error:
        if error.code == 404:
            raise ValueError(f"OSS CAD Suite release {version!r} does not exist") from error
        raise

    tag = release.get("tag_name") if isinstance(release, dict) else None
    if not isinstance(tag, str) or not re.fullmatch(r"[\w][\w./-]*", tag):
        raise ValueError(f"Invalid OSS CAD Suite release tag: {tag!r}")
    if release.get("draft") or (version != "latest" and tag != version):
        raise ValueError(f"OSS CAD Suite release {version!r} does not exist")
    return tag


def update(version: str) -> None:
    original = CMAKE.read_bytes()
    contents = original.decode("utf-8")
    pins = list(PIN.finditer(contents))
    if len(pins) != 1:
        raise ValueError(f"Expected exactly one OSS CAD Suite version in {CMAKE.name}")
    pin = pins[0]
    current = pin[1]
    if version != "latest" and version == current:
        return

    target = resolve_release(version)
    if target == current:
        return

    status = subprocess.check_output(
        ["git", "status", "--porcelain", "--", CMAKE.name], cwd=ROOT,
    )
    if status:
        raise ValueError(f"Commit or stash existing changes to {CMAKE.name} before updating")

    start, end = pin.span(1)
    updated = (contents[:start] + target + contents[end:]).encode("utf-8")
    compare = (
        f"https://github.com/{REPOSITORY}/compare/"
        f"{quote(current, safe='')}...{quote(target, safe='')}"
    )
    CMAKE.write_bytes(updated)
    try:
        subprocess.run(
            [
                "git", "commit", "--signoff", "--only",
                "-m", f"chore(oss-cad-suite): Update to {target}",
                "-m", compare, "--", CMAKE.name,
            ],
            cwd=ROOT,
            check=True,
        )
    except (OSError, subprocess.CalledProcessError):
        if CMAKE.read_bytes() == updated:
            CMAKE.write_bytes(original)
        raise


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "version", nargs="?", default="latest", help="GitHub release tag (default: latest)",
    )
    args = parser.parse_args()
    try:
        update(args.version)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
