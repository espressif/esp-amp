#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Reject P4 subcore links that restore absolute ROM libc/runtime exports."""
import argparse
import os
from pathlib import Path
import re
import subprocess


def forbidden_symbols(symbols, runtime_exports):
    defined = []
    for line in symbols.splitlines():
        fields = line.split()
        if len(fields) < 3 or len(fields[1]) != 1:
            continue
        try:
            address = int(fields[2], 16)
        except ValueError:
            continue
        defined.append((fields[0], fields[1], address))
    if not defined:
        raise ValueError('No defined symbols in nm output')
    return sorted({
        name for name, kind, address in defined
        if kind.upper() == 'A' and (name, address) in runtime_exports
    })


def runtime_exports(directory):
    scripts = [
        path for path in directory.glob('*.ld')
        if any(group in path.name for group in ('.newlib', '.libc', '.libgcc', '.rvfp'))
    ]
    if not scripts:
        raise RuntimeError(f'No ROM runtime export scripts found in {directory}')
    exports = set()
    # SDK scripts also export pointers to ROM-managed data in SRAM.
    assignment = re.compile(r'^\s*(?:PROVIDE\s*\(\s*)?([A-Za-z_]\w*)\s*=\s*(0x[0-9a-fA-F]+)\s*[;)]', re.M)
    for path in scripts:
        exports.update((name, int(address, 16)) for name, address in assignment.findall(path.read_text()))
    if not exports:
        raise RuntimeError(f'No runtime symbols found in {directory}')
    return exports


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('build_dir', type=Path)
    parser.add_argument('--idf-path', type=Path, default=os.environ.get('IDF_PATH'))
    parser.add_argument('--nm', default='riscv32-esp-elf-nm')
    args = parser.parse_args()
    if args.idf_path is None:
        parser.error('IDF_PATH or --idf-path is required')
    exports = runtime_exports(args.idf_path / 'components/esp_rom/esp32p4/ld')
    images = sorted(path for path in args.build_dir.glob('*/*.elf') if path.parent.name != 'bootloader')
    if not images:
        raise RuntimeError(f'No subcore ELF images found in {args.build_dir}')
    for image in images:
        symbols = subprocess.check_output([args.nm, '--defined-only', '--format=posix', str(image)], text=True)
        forbidden = forbidden_symbols(symbols, exports)
        if forbidden:
            raise RuntimeError(f'{image}: ROM runtime exports: {", ".join(forbidden)}')
    print(f'Private runtime symbol checks passed for {len(images)} P4 subcore images')


if __name__ == '__main__':
    main()
