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
def test_rpmsg_clients(dut: Dut) -> None:
    replies = [dut.expect(rb"client: (\d+) round (\d+) sum (\d+)", timeout=15) for _ in range(9)]
    assert sorted(tuple(map(int, reply.groups())) for reply in replies) == [
        (address, n, 38 + address + n) for address in (2, 3, 4) for n in (1, 2, 3)
    ]
    log = Path(dut.logfile).read_text(errors="replace")
    boots = re.findall(r"supervisor: Boot (\d+) ready", log)
    assert boots == (["1", "2"] if dut.app.sdkconfig.get("ESP_AMP_SUBCORE_RELOAD") else ["1"])
    if len(boots) == 2:
        for address in (2, 3):
            assert log.index(f"{address} closed after LINK_DOWN on boot 1") < log.index(f"{address} opened on boot 2")
        assert "4 opened on boot 2" in log
