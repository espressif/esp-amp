# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0

import pytest
from pytest_embedded_idf import IdfDut


@pytest.mark.target("esp32p4")
@pytest.mark.target("esp32c6")
@pytest.mark.target("esp32c5")
@pytest.mark.env("generic")
def test_subcore_reload(dut: IdfDut, pytestconfig: pytest.Config) -> None:
    group = pytestconfig.getoption("--reload-group")
    if group:
        available = sorted({tag for case in dut.test_menu for tag in case.groups})
        assert group in available, f"No reload cases for {group!r} in this build. Available groups: {available}"
    dut.run_all_single_board_cases(group=group, reset=True, timeout=30)
