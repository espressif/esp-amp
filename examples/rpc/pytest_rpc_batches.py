# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: CC0-1.0

from pathlib import Path
import re

import pytest
from pytest_embedded import Dut


@pytest.mark.target("esp32p4")
@pytest.mark.target("esp32c6")
@pytest.mark.target("esp32c5")
@pytest.mark.env("generic")
def test_rpc_batches(dut: Dut) -> None:
    dut.expect_exact("Both RPC batches complete", timeout=25)
    log = Path(dut.logfile).read_text(errors="replace")
    main_client = Path(dut.app.app_path).name == "maincore_client_subcore_server"
    expected = []
    for base in ([10000, 20000, 30000] if main_client else [0]):
        for i in range(10):
            a = base + i
            expected.append((a, a + 1, 2 * a + 1, 2 * a + 1))
    replies = re.findall(r"rpc cmd add\((\d+), (\d+)\): expected=(\d+), actual=(\d+), PASS", log)
    assert sorted(tuple(map(int, reply)) for reply in replies) == sorted(expected)
    boots = 2 if dut.app.sdkconfig.get("ESP_AMP_SUBCORE_RELOAD") else 1
    assert log.count("RPC transport ready") == boots
    assert log.count("RPC transport stopped") == boots - 1
