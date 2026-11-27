# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0

import pytest


def pytest_addoption(parser: pytest.Parser) -> None:
    parser.addoption("--reload-group", metavar="TAG", help="Run the Unity cases with this component tag")
