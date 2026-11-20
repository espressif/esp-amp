#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Bundle the matching ROM and synthetic eFuses for older P4 firmware."""
import argparse
import json
import os
from pathlib import Path
import shutil
import struct


def prepare(build_dir):
    config = json.loads((build_dir / "config/sdkconfig.json").read_text())
    if config.get("IDF_TARGET") != "esp32p4":
        return
    old_rom = config.get("ESP32P4_SELECTS_REV_LESS_V3") or config.get("ESP32P4_REV_MAX_FULL", 399) < 300
    if not old_rom:
        return
    candidates = []
    if os.environ.get("ESP_ROM_ELF_DIR"):
        candidates.append(Path(os.environ["ESP_ROM_ELF_DIR"]) / "esp32p4_rev0_rom.elf")
    tools = Path(os.environ.get("IDF_TOOLS_PATH", Path.home() / ".espressif"))
    candidates.extend(sorted((tools / "tools/esp-rom-elfs").glob("*/esp32p4_rev0_rom.elf"), reverse=True))
    rom = next((p for p in candidates if p.is_file()), None)
    if rom is None:
        raise RuntimeError("Install esp-rom-elfs with idf_tools.py before packaging older P4 firmware")
    shutil.copy2(rom, build_dir / "emulator-rom.elf")
    # QEMU-compatible 336-byte layout, matching upstream tools/make-efuse.py.
    # P4 wafer fields: BLK1 minor [64:67], major [68:69] + [87]. A nonzero
    # revision prevents ESP Emulator from seeding its rev3 defaults.
    revision = max(100, config.get("ESP32P4_REV_MIN_FULL", 1))
    major, minor = divmod(revision, 100)
    if revision > config.get("ESP32P4_REV_MAX_FULL", 199):
        raise RuntimeError("No supported old-P4 revision for this firmware")
    words = [0] * 84
    words[6] = 0xC4000001  # factory MAC 24:0a:c4:00:00:01
    words[7] = 0x240A
    words[8] = minor | ((major & 3) << 4) | ((major >> 2) << 23)
    # Serialize 84 unsigned 32-bit words as little-endian bytes (336 bytes).
    (build_dir / "emulator.efuse.bin").write_bytes(struct.pack("<84I", *words))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build_dir", type=Path)
    prepare(parser.parse_args().build_dir.resolve())
