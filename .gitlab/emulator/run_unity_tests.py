#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Run unchanged ESP-AMP Unity tests against an ESP Emulator instance."""
import argparse
import os
import socket
from pathlib import Path
import subprocess
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "common"))
from check_unity_report import validate

from uart_bridge import CLIENT_READY_SIGNAL, serial_endpoint, unused_tcp_port


@pytest.fixture(autouse=True)
def emulator_serial_adapter(dut):
    dut.serial.proc.write(CLIENT_READY_SIGNAL)
    dut.serial.proc.flush()

    def reset():
        with socket.create_connection(("127.0.0.1", int(os.environ["ESP_AMP_EMULATOR_CONTROL_PORT"])), timeout=10) as control:
            control.sendall(b"reset\n")
            reply = control.recv(256)
            if reply.strip() != b"ok":
                raise RuntimeError(f"ESP Emulator reset failed: {reply!r}")
        # Unity leaves an "Enter next test" prompt after each case. Consume
        # through the new ROM banner so pytest cannot mistake that stale prompt
        # for the readiness of the rebooted device and send input during boot.
        dut.expect_exact("ESP-ROM:", timeout=30)

    dut._hard_reset_func = reset


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--target", required=True, choices=("esp32p4", "esp32c6"))
    parser.add_argument("--build-dir", required=True, type=Path)
    parser.add_argument("--timeout", type=int, default=600)
    args = parser.parse_args()
    build_dir = args.build_dir.resolve()
    control_port = unused_tcp_port()
    env = os.environ.copy()
    env["ESP_AMP_EMULATOR_CONTROL_PORT"] = str(control_port)
    env["PYTHONPATH"] = str(Path(__file__).parent) + os.pathsep + env.get("PYTHONPATH", "")
    report = build_dir / "result.xml"
    report.unlink(missing_ok=True)
    with serial_endpoint(build_dir, args.target, control_port, timeout_seconds=args.timeout) as port:
        result = subprocess.run([
            sys.executable, "-m", "pytest", "-p", "run_unity_tests",
            "--embedded-services=serial,idf", "--port", port,
            "--target", args.target, "--build-dir", str(build_dir),
            "--junit-xml", str(report),
            "--root-logdir", str(build_dir / "test-logs"),
            str(Path.cwd()),
        ], env=env)
    if result.returncode:
        return result.returncode
    validate(report)
    return 0


if __name__ == "__main__":
    sys.exit(main())
