# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "common"))
from check_unity_report import validate


class UnityReports(unittest.TestCase):
    def check_report(self, xml):
        with tempfile.TemporaryDirectory() as directory:
            report = Path(directory) / "result.xml"
            report.write_text(xml)
            return validate(report)

    def test_multiple_cases_on_one_xml_line(self):
        self.assertEqual(self.check_report('<testsuites><testsuite><testcase is_unity_case="1"/><testcase is_unity_case="1"/></testsuite></testsuites>'), 2)

    def test_python_wrapper_does_not_count_as_unity_execution(self):
        with self.assertRaisesRegex(ValueError, "No Unity"):
            self.check_report('<testsuite><testcase name="test_lp_core"/></testsuite>')

    def test_all_skipped_is_not_success(self):
        with self.assertRaisesRegex(ValueError, "No Unity"):
            self.check_report('<testsuite><testcase is_unity_case="1"><skipped/></testcase></testsuite>')

    def test_failed_case_is_not_success(self):
        with self.assertRaisesRegex(ValueError, "failed"):
            self.check_report('<testsuite><testcase is_unity_case="1"><failure/></testcase></testsuite>')
