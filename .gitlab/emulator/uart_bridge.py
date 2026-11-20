# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0

#!/usr/bin/env python3
"""Expose an ESP-IDF artifact as a local serial endpoint."""

from __future__ import annotations

import json
import os
import pty
import select
import shlex
import socket
import subprocess
import threading
import time
import tty
from contextlib import ExitStack, contextmanager
from pathlib import Path
from typing import Iterator

from install import resolve


CLIENT_READY_SIGNAL = b"\x00ESP_AMP_EMULATOR_READY\x00"


def unused_tcp_port() -> int:
    """Ask the host for a currently unused TCP port."""
    with socket.socket() as listener:
        listener.bind(("127.0.0.1", 0))
        return int(listener.getsockname()[1])


def connect_with_retry(port: int, process: subprocess.Popen[str]) -> socket.socket:
    """Connect before boot output can be lost by the emulator UART server."""
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        if process.poll() is not None:
            raise RuntimeError(f"ESP Emulator exited {process.returncode}")
        try:
            connection = socket.create_connection(("127.0.0.1", port), timeout=0.1)
            connection.settimeout(None)
            return connection
        except OSError:
            time.sleep(0.01)
    raise RuntimeError("ESP Emulator UART endpoint did not start")


def write_terminal(terminal_master: int, payload: bytes | bytearray) -> None:
    """Write one complete payload to the pseudo-terminal."""
    remaining = memoryview(payload)
    while remaining:
        remaining = remaining[os.write(terminal_master, remaining) :]


def relay_serial(
    terminal_master: int, emulator_uart: socket.socket, stopped: threading.Event
) -> None:
    """Relay the emulator UART socket through a local pseudo-terminal."""
    # Pyserial flushes a PTY when opening it. Hold early boot output until the
    # pytest plugin confirms that serial initialization is complete.
    buffered_output = bytearray()
    buffered_input = bytearray()
    client_ready = False
    try:
        sources = [emulator_uart, terminal_master]
        while not stopped.is_set():
            readable, _, _ = select.select(sources, [], [], 0.1)
            for source in readable:
                if source is emulator_uart:
                    payload = source.recv(4096)
                    if payload and client_ready:
                        write_terminal(terminal_master, payload)
                    elif payload:
                        buffered_output.extend(payload)
                else:
                    payload = os.read(terminal_master, 4096)
                    if payload and client_ready:
                        emulator_uart.sendall(payload)
                    elif payload:
                        buffered_input.extend(payload)
                        marker = buffered_input.find(CLIENT_READY_SIGNAL)
                        if marker >= 0:
                            passthrough = (
                                buffered_input[:marker]
                                + buffered_input[marker + len(CLIENT_READY_SIGNAL) :]
                            )
                            buffered_input.clear()
                            client_ready = True
                            if buffered_output:
                                write_terminal(terminal_master, buffered_output)
                                buffered_output.clear()
                            if passthrough:
                                emulator_uart.sendall(passthrough)
                if not payload:
                    return
    except OSError:
        if not stopped.is_set():
            raise


@contextmanager
def serial_endpoint(
    artifact_dir: Path,
    target: str,
    control_port: int,
    emulator: Path | None = None,
    timeout_seconds: int = 120,
) -> Iterator[str]:
    """Run one artifact and yield its pseudo-terminal device path."""
    if timeout_seconds <= 0:
        raise RuntimeError("timeout must be positive")

    artifact_dir = artifact_dir.resolve()
    firmware = artifact_dir / "merged-flash.bin"
    if not firmware.is_file():
        raise RuntimeError(f"missing merged flash image: {firmware}")

    emulator = emulator or resolve(artifact_dir)
    emulator_port = unused_tcp_port()
    with ExitStack() as cleanup:
        terminal_master, terminal_slave = pty.openpty()
        cleanup.callback(os.close, terminal_master)
        cleanup.callback(os.close, terminal_slave)
        tty.setraw(terminal_slave)
        endpoint = os.ttyname(terminal_slave)
        command = [
            str(emulator), "--chip", target, "--firmware", str(firmware),
            "--net", "user", "--uart-tcp", f"127.0.0.1:{emulator_port}",
            "--control-tcp", f"127.0.0.1:{control_port}",
            "--timeout", f"{timeout_seconds}s", "--log-color", "never",
        ]
        if (artifact_dir / "emulator-rom.elf").is_file():
            command.extend(["--rom", str(artifact_dir / "emulator-rom.elf"),
                            "--efuse", str(artifact_dir / "emulator.efuse.bin")])
        print(f"$ {shlex.join(command)}", flush=True)
        log = cleanup.enter_context((artifact_dir / "emulator.log").open("w", encoding="utf-8"))
        process = subprocess.Popen(command, cwd=artifact_dir, stdout=log,
                                   stderr=subprocess.STDOUT, text=True)
        cleanup.callback(stop_process, process)
        emulator_uart = connect_with_retry(emulator_port, process)
        cleanup.callback(emulator_uart.close)
        stopped = threading.Event()
        relay = threading.Thread(target=relay_serial,
                                 args=(terminal_master, emulator_uart, stopped), daemon=True)
        relay.start()
        cleanup.callback(stop_relay, stopped, emulator_uart, relay)
        yield endpoint


def stop_process(process: subprocess.Popen) -> None:
    """Reap the emulator even if startup or pytest fails."""
    if process.poll() is None:
        process.terminate()
        try:
            process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait(timeout=5)


def stop_relay(stopped: threading.Event, uart: socket.socket, relay: threading.Thread) -> None:
    stopped.set()
    try:
        uart.shutdown(socket.SHUT_RDWR)
    except OSError:
        pass
    relay.join(timeout=1)
