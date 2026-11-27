# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: CC0-1.0

import pytest
from pytest_embedded import Dut


@pytest.mark.target("esp32p4")
@pytest.mark.target("esp32c6")
@pytest.mark.target("esp32c5")
@pytest.mark.env("generic")
def test_sample_stream(dut: Dut) -> None:
    for batch in (1, 2):
        for sample in (0, 1):
            dut.expect_exact(f"Batch {batch} received sample {sample}", timeout=10)
        if batch == 1 and dut.app.sdkconfig.get("ESP_AMP_SUBCORE_RELOAD"):
            dut.expect_exact("Receiver saw LINK_DOWN", timeout=5)
            dut.expect_exact("Supervisor restarted producer", timeout=10)
    dut.expect_exact("Receiver finished", timeout=5)
