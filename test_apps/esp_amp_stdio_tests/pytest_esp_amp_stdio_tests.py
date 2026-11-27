# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: CC0-1.0

from pathlib import Path
import re

from elftools.elf.elffile import ELFFile

import pytest
from pytest_embedded import Dut


@pytest.mark.target("esp32c6")
@pytest.mark.target("esp32p4")
@pytest.mark.env("generic")
@pytest.mark.parametrize("mode", [0, 1, 2])
def test_console_contract(dut: Dut, mode: int) -> None:
    config = dut.app.sdkconfig
    muted = config.get("ESP_CONSOLE_NONE", False)
    assert not (muted and not config.get("ESP_AMP_SYSTEM_ENABLE_SUPPLICANT", False)), (
        "The silent panic profile needs the public supplicant panic notification"
    )
    dut.expect_exact("STDIO_CONTROL_READY", timeout=30)
    dut.write(str(mode))
    if mode == 0:
        dut.expect_exact("STDIO_CONTROL_QUEUED", timeout=10)
        if not muted:
            for marker in ("STDIO_EARLY", "STDIO_UNREADY", "STDIO_READY", "STDIO_PUTS_READY"):
                if marker not in Path(dut.logfile).read_text(errors="replace"):
                    dut.expect_exact(marker, timeout=10)
    elif not muted:
        dut.expect_exact("ELF file SHA256:", timeout=10)
        dut.expect_exact("No SHA256 Embedded", timeout=10)
    dut.write("d")
    dut.expect_exact("STDIO_CONTROL_PASS", timeout=10)
    output = Path(dut.logfile).read_text(errors="replace")
    if muted:
        for marker in ("STDIO_EARLY", "STDIO_UNREADY", "STDIO_READY", "STDIO_PUTS_READY",
                       "abort() was called", "assert failed on subcore"):
            assert marker not in output
    elif mode == 1:
        assert "abort() was called" in output
    elif mode == 2:
        assert "assert failed on subcore" in output

    if dut.app.target == "esp32p4" and mode != 0 and not muted:
        assert_p4_load_pc(output, Path(dut.app.binary_path))


def assert_p4_load_pc(output: str, binary_path: Path) -> None:
    match = re.search(r"LDPC0\s*:\s*0x([0-9a-fA-F]+)", output)
    assert match, "The P4 panic dump must contain its extended registers"
    pc = int(match.group(1), 16)
    with (binary_path / "subcore/subcore_stdio_console.elf").open("rb") as image:
        elf = ELFFile(image)
        executable = [(int(section["sh_addr"]), int(section["sh_size"]))
                      for section in elf.iter_sections() if int(section["sh_flags"]) & 4]
    # The private panic path records a load PC in the subcore, not a dump-buffer pointer.
    assert pc == 0 or any(start <= pc < start + size for start, size in executable), hex(pc)
