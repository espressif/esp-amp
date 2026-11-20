# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
import os
import signal
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from uart_bridge import serial_endpoint, unused_tcp_port


class EmulatorStartup(unittest.TestCase):
    def test_missing_uart_reaps_process_and_closes_terminals(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "merged-flash.bin").write_bytes(b"test image")
            pid_file = root / "pid"
            binary = root / "emulator"
            binary.write_text(f'#!{sys.executable}\nimport os,time\nopen({str(pid_file)!r}, "w").write(str(os.getpid()))\ntime.sleep(60)\n')
            binary.chmod(0o755)
            before = len(os.listdir("/dev/fd"))
            try:
                with self.assertRaisesRegex(RuntimeError, "UART endpoint"):
                    with serial_endpoint(root, "esp32c6", unused_tcp_port(), emulator=binary):
                        self.fail("A missing UART endpoint must not be yielded")
                pid = int(pid_file.read_text())
                with self.assertRaises(ProcessLookupError):
                    os.kill(pid, 0)
                self.assertEqual(len(os.listdir("/dev/fd")), before)
            finally:
                if pid_file.exists():
                    try:
                        os.kill(int(pid_file.read_text()), signal.SIGTERM)
                    except ProcessLookupError:
                        pass
