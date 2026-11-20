#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Validate a pytest-embedded JUnit report and print executed Unity cases."""
import sys
import xml.etree.ElementTree as ET


def validate(path):
    cases = list(ET.parse(path).getroot().iter("testcase"))
    if any(case.find("failure") is not None or case.find("error") is not None for case in cases):
        raise ValueError("JUnit report contains failed tests")
    executed = [case for case in cases if case.get("is_unity_case") == "1" and case.find("skipped") is None]
    if not executed:
        raise ValueError("No Unity test cases executed")
    return len(executed)


if __name__ == "__main__":
    try:
        print(validate(sys.argv[1]))
    except (OSError, ET.ParseError, ValueError) as error:
        print(f"Invalid Unity report: {error}", file=sys.stderr)
        sys.exit(1)
