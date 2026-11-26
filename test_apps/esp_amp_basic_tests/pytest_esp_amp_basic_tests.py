# SPDX-FileCopyrightText: 2024-2025 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: CC0-1.0

from pathlib import Path
import re

import pytest
from pytest_embedded import Dut


@pytest.mark.target("esp32c6")
@pytest.mark.target("esp32p4")
@pytest.mark.target("esp32c5")
@pytest.mark.env("generic")
def test_lp_core(dut: Dut) -> None:
    dut.run_all_single_board_cases(reset=True, timeout=60)
    output = Path(dut.logfile).read_text(errors="replace")
    for line in (
        "STDIO printf 7",
        "STDIO vprintf ok",
        "STDIO stdout 5",
        "STDIO stderr err",
        "PQRSA STDIO_CHARS",
        'STDIO_PERCENT %',
        'STDIO_MIN -9223372036854775808',
        'STDIO_MAX 18446744073709551615 ffffffffffffffff',
        'STDIO_FIELDS [-0007][12   ][xy][]',
        'STDIO_ZERO [][00][000000ab]',
        'STDIO_PTR 0x00001234',
        'STDIO_BITS 1.1.',
        'STDIO_CHAR [  Z]',
        "STDIO_ERRORS_OK",
    ):
        assert line in output
    assert re.search(r"STDIO_PUTS\r?\nSTDIO_AFTER", output)
    assert "STDIO_LONG " + "A" * 200 + "\n" in output.replace("\r", "")
    assert "STDIO_EOL\n" in output.replace("\r", "")

    for value in (0, 9, 10, 4294967295, 4294967296, 9999999999999999999, 10000000000000000000, 18446744073709551615):
        assert f"STDIO_U64 {value} {value:x}" in output
    assert "STDIO_BITS64 1" + "." * 62 + "1\n" in output.replace("\r", "")
