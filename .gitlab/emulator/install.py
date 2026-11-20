#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0

"""Resolve or install the selected ESP Emulator release."""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import platform
import re
import shutil
import stat
import subprocess
import sys
import tarfile
import tempfile
import urllib.request
from pathlib import Path


RELEASE_API = "https://api.github.com/repos/espressif/esp-emulator/releases"
PLATFORM_ASSETS = {
    ("Linux", "x86_64"): "x86_64-unknown-linux-gnu",
    ("Linux", "aarch64"): "aarch64-unknown-linux-gnu",
    ("Darwin", "arm64"): "aarch64-apple-darwin",
}


def release_info() -> dict:
    """Resolve one stable release, or use the pipeline's shared selection."""
    metadata = os.environ.get("ESP_EMULATOR_RELEASE_FILE")
    version = os.environ.get("ESP_EMULATOR_VERSION", "latest").removeprefix("v")
    if metadata:
        release = json.loads(Path(metadata).read_text())
    else:
        endpoint = "latest" if version == "latest" else "tags/v" + version
        request = urllib.request.Request(
            RELEASE_API + "/" + endpoint,
            headers={"Accept": "application/vnd.github+json", "User-Agent": "esp-amp-ci"},
        )
        with urllib.request.urlopen(request, timeout=60) as response:
            release = json.load(response)
    if release.get("draft") or release.get("prerelease"):
        raise RuntimeError("ESP Emulator release must be a stable published release")
    if version != "latest" and release["tag_name"].removeprefix("v") != version:
        raise RuntimeError("ESP Emulator release does not match ESP_EMULATOR_VERSION")
    return release


def parse_args() -> argparse.Namespace:
    """Parse release resolution or installation arguments."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path)
    parser.add_argument("--resolve-release", type=Path, metavar="FILE")
    return parser.parse_args()


def verify_binary(binary: Path, expected_version: str | None = None) -> str:
    """Require an executable and return its exact reported version."""
    if not binary.is_file() or not os.access(binary, os.X_OK):
        raise RuntimeError(f"ESP Emulator is not executable: {binary}")
    result = subprocess.run(
        [str(binary), "--version"], check=True, capture_output=True, text=True, timeout=10,
    )
    match = re.search(r"^esp-emu (\S+)\s*$", result.stdout, re.MULTILINE)
    if not match or (expected_version and match.group(1) != expected_version):
        raise RuntimeError(f"Unexpected ESP Emulator version: {result.stdout.strip()}")
    return match.group(1)


def platform_asset() -> str:
    """Return the release platform for the current host."""
    machine = platform.machine().lower()
    if machine == "amd64":
        machine = "x86_64"
    if machine == "arm64" and platform.system() == "Linux":
        machine = "aarch64"
    key = (platform.system(), machine)
    try:
        return PLATFORM_ASSETS[key]
    except KeyError as error:
        raise RuntimeError(f"unsupported ESP Emulator host: {key}") from error


def sha256(path: Path) -> str:
    """Return the SHA-256 digest of a file."""
    digest = hashlib.sha256()
    with path.open("rb") as archive:
        for chunk in iter(lambda: archive.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def archive_binary(archive: tarfile.TarFile) -> tarfile.TarInfo:
    """Select the only esp-emu binary in an archive."""
    candidates = [
        member
        for member in archive.getmembers()
        if member.isfile() and Path(member.name).name == "esp-emu"
    ]
    if len(candidates) != 1:
        raise RuntimeError("release must contain exactly one esp-emu binary")
    return candidates[0]


def record_binary(build_dir: Path, binary: Path, version: str, **release) -> Path:
    """Retain the exact executable identity for every test, including failures."""
    build_dir.mkdir(parents=True, exist_ok=True)
    info = dict(release, version=version, binary_sha256=sha256(binary))
    (build_dir / "emulator-info.json").write_text(json.dumps(info, indent=2) + "\n")
    print(f"ESP Emulator {version}, SHA256 {info['binary_sha256']}", file=sys.stderr)
    return binary


def install(build_dir: Path) -> Path:
    """Install the resolved release and verify its published archive digest."""
    build_dir = build_dir.expanduser().resolve()
    release = release_info()
    tag = release["tag_name"]
    version = tag.removeprefix("v")
    name = f"esp-emu-{version}-{platform_asset()}.tar.gz"
    asset = next((asset for asset in release["assets"] if asset["name"] == name), None)
    if asset is None:
        raise RuntimeError(f"ESP Emulator release is missing {name}")
    digest = asset.get("digest", "") or ""
    if not re.fullmatch(r"sha256:[0-9a-fA-F]{64}", digest):
        raise RuntimeError(f"ESP Emulator asset has no SHA256 digest: {name}")
    expected_sha256 = digest.split(":", 1)[1].lower()
    url = asset["browser_download_url"]
    install_dir = build_dir / "esp-emulator"
    install_dir.mkdir(parents=True, exist_ok=True)
    binary = install_dir / "esp-emu"
    with tempfile.TemporaryDirectory(prefix="esp-emulator-install-") as temporary:
        archive_path = Path(temporary) / name
        with urllib.request.urlopen(url, timeout=60) as response:
            with archive_path.open("wb") as output:
                shutil.copyfileobj(response, output)
        actual_sha256 = sha256(archive_path)
        if actual_sha256 != expected_sha256:
            raise RuntimeError(
                f"ESP Emulator SHA-256 mismatch: expected {expected_sha256}, got {actual_sha256}"
            )
        with tarfile.open(archive_path, "r:gz") as archive:
            source = archive.extractfile(archive_binary(archive))
            if source is None:
                raise RuntimeError("failed to read esp-emu from release")
            candidate = Path(temporary) / "esp-emu"
            with candidate.open("wb") as output:
                shutil.copyfileobj(source, output)
            candidate.chmod(candidate.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
            verify_binary(candidate, version)
            installed = install_dir / "esp-emu.new"
            shutil.copy2(candidate, installed)
            installed.replace(binary)
    return record_binary(build_dir, binary, version, tag=tag,
                         release_url=release["html_url"], asset_url=url,
                         archive_sha256=actual_sha256)


def resolve(build_dir: Path) -> Path:
    """Use an explicit local executable or the selected stable release."""
    override = os.environ.get("ESP_EMULATOR")
    if not override:
        return install(build_dir)
    binary = Path(override).expanduser().resolve()
    expected = os.environ.get("ESP_EMULATOR_VERSION", "latest").removeprefix("v")
    release = {}
    if os.environ.get("ESP_EMULATOR_RELEASE_FILE"):
        selected = release_info()
        expected = selected["tag_name"].removeprefix("v")
        release = {"tag": selected["tag_name"], "release_url": selected["html_url"]}
    version = verify_binary(binary, None if expected == "latest" else expected)
    return record_binary(build_dir.resolve(), binary, version, source="ESP_EMULATOR", **release)


def main() -> int:
    """Resolve release metadata once, or print an installed executable path."""
    args = parse_args()
    if args.resolve_release:
        release = release_info()
        args.resolve_release.write_text(json.dumps(release, indent=2) + "\n")
        print(f"Selected ESP Emulator {release['tag_name']}")
    elif args.build_dir:
        print(resolve(args.build_dir))
    else:
        raise RuntimeError("provide --build-dir or --resolve-release FILE")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        print(f"error: {error}", file=sys.stderr)
        sys.exit(1)
