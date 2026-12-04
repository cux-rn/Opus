# SPDX-License-Identifier: GPL-3.0-or-later
"""Minimal Qt 6 installer for the post-6.10 online repository layout.

aqtinstall (3.3.0) does not understand the per-compiler repository layout that
Qt uses from 6.11 on (qt6_6113/qt6_6113_msvc2022_64/...). This script installs
exactly the packages Opus needs:

  * reads Updates.xml from the official server and checks it against the
    official .sha256 file;
  * downloads each archive (optionally from a faster mirror) and checks it
    against the .sha1 published on the official server;
  * extracts the archives with 7-Zip into <out>.

Usage:
  python -I tools/install_qt.py --version 6.11.3 --out D:/Tool/Qt \
      --modules qtshadertools qtmultimedia qtimageformats \
      --mirror https://mirrors.ustc.edu.cn/qtproject
"""
from __future__ import annotations

import argparse
import hashlib
import shutil
import subprocess
import sys
import time
import urllib.request
import xml.etree.ElementTree as ET
from pathlib import Path

OFFICIAL = "https://download.qt.io"
REPO = "online/qtsdkrepository/windows_x86/desktop"


def fetch(url: str, retries: int = 4) -> bytes:
    for attempt in range(retries):
        try:
            with urllib.request.urlopen(url, timeout=60) as resp:
                return resp.read()
        except OSError as exc:  # network errors, HTTP errors
            if attempt == retries - 1:
                raise RuntimeError(f"failed to fetch {url}: {exc}") from exc
            time.sleep(2 * (attempt + 1))
    raise AssertionError("unreachable")


def download(url: str, dest: Path, retries: int = 4) -> None:
    for attempt in range(retries):
        try:
            tmp = dest.with_suffix(dest.suffix + ".part")
            with urllib.request.urlopen(url, timeout=120) as resp, open(tmp, "wb") as out:
                total = int(resp.headers.get("Content-Length") or 0)
                done, next_report = 0, 0.25
                while chunk := resp.read(1 << 20):
                    out.write(chunk)
                    done += len(chunk)
                    if total and done / total >= next_report:
                        print(f"    {dest.name[:48]}… {done * 100 // total}%", flush=True)
                        next_report += 0.25
            tmp.replace(dest)
            return
        except OSError as exc:
            if attempt == retries - 1:
                raise RuntimeError(f"failed to download {url}: {exc}") from exc
            print(f"    retry {attempt + 1}: {exc}", flush=True)
            time.sleep(3 * (attempt + 1))


def sha1_of(path: Path) -> str:
    h = hashlib.sha1()
    with open(path, "rb") as f:
        while chunk := f.read(1 << 20):
            h.update(chunk)
    return h.hexdigest()


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--version", required=True, help="e.g. 6.11.3")
    ap.add_argument("--arch", default="win64_msvc2022_64")
    ap.add_argument("--modules", nargs="*", default=[])
    ap.add_argument("--out", required=True)
    ap.add_argument("--mirror", default=OFFICIAL, help="base URL serving the same tree as download.qt.io")
    ap.add_argument("--sevenzip", default="7z")
    args = ap.parse_args()

    vnum = args.version.replace(".", "")
    short = args.arch.removeprefix("win64_")
    rel = f"{REPO}/qt6_{vnum}/qt6_{vnum}_{short}"
    official_base = f"{OFFICIAL}/{rel}"
    mirror_base = f"{args.mirror.rstrip('/')}/{rel}"

    out = Path(args.out)
    cache = out / "_downloads" / args.version
    cache.mkdir(parents=True, exist_ok=True)

    print(f"[1/3] Updates.xml from {official_base}", flush=True)
    xml_bytes = fetch(f"{official_base}/Updates.xml")
    expected = fetch(f"{official_base}/Updates.xml.sha256").decode().split()[0].lower()
    actual = hashlib.sha256(xml_bytes).hexdigest()
    if actual != expected:
        print(f"Updates.xml sha256 mismatch: {actual} != {expected}", file=sys.stderr)
        return 1
    root = ET.fromstring(xml_bytes)
    packages = {p.findtext("Name"): p for p in root.iter("PackageUpdate")}

    wanted = [f"qt.qt6.{vnum}.{args.arch}"] + [f"qt.qt6.{vnum}.addons.{m}.{args.arch}" for m in args.modules]
    missing = [w for w in wanted if w not in packages]
    if missing:
        print("unknown packages: " + ", ".join(missing), file=sys.stderr)
        return 1

    jobs: list[tuple[str, str]] = []  # (package path, archive file name)
    for name in wanted:
        pkg = packages[name]
        version = pkg.findtext("Version")
        archives = [a.strip() for a in (pkg.findtext("DownloadableArchives") or "").split(",") if a.strip()]
        for archive in archives:
            jobs.append((name, f"{version}{archive}"))

    print(f"[2/3] downloading {len(jobs)} archives", flush=True)
    for name, fname in jobs:
        dest = cache / fname
        want_sha1 = fetch(f"{official_base}/{name}/{fname}.sha1").decode().split()[0].lower()
        if dest.exists() and sha1_of(dest) == want_sha1:
            print(f"  cached  {fname[:70]}", flush=True)
            continue
        print(f"  get     {fname[:70]}", flush=True)
        download(f"{mirror_base}/{name}/{fname}", dest)
        got = sha1_of(dest)
        if got != want_sha1:
            dest.unlink(missing_ok=True)
            print(f"sha1 mismatch for {fname}: {got} != {want_sha1}", file=sys.stderr)
            return 1

    # Archives in this layout have no "<version>/<arch>/" prefix inside them,
    # so they are extracted straight into the install prefix.
    prefix = out / args.version / short
    prefix.mkdir(parents=True, exist_ok=True)
    print(f"[3/3] extracting into {prefix}", flush=True)
    seven = shutil.which(args.sevenzip) or args.sevenzip
    for _, fname in jobs:
        res = subprocess.run([seven, "x", "-y", "-bso0", "-bsp0", f"-o{prefix}", str(cache / fname)])
        if res.returncode != 0:
            print(f"7z failed on {fname}", file=sys.stderr)
            return 1

    qtconf = prefix / "bin" / "qt.conf"
    if not qtconf.exists():
        qtconf.write_text("[Paths]\nPrefix=..\n", encoding="utf-8")
    print(f"done: {prefix}", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
