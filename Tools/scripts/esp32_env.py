"""Shared helpers for the ESP32 bench scripts: repo and tool paths, board build info, OpenOCD.

Overrides: ESP32_TOOLCHAIN (dir with xtensa-*-elf-* binaries), ESP32_OPENOCD (openocd-esp32 dir),
ESP32_PORT (default serial port).

AP_FLAKE8_CLEAN
"""

import glob
import os
import re
import socket
import subprocess
import time

REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
ESPRESSIF = os.path.expanduser("~/.espressif/tools")
TCL_END = b"\x1a"


def latest(pattern):
    found = sorted(glob.glob(pattern))
    if not found:
        raise SystemExit(f"not found: {pattern}")
    return found[-1]


def toolchain_dir():
    return os.environ.get("ESP32_TOOLCHAIN") or latest(f"{ESPRESSIF}/xtensa-esp-elf/*/xtensa-esp-elf/bin")


def openocd_dir():
    return os.environ.get("ESP32_OPENOCD") or latest(f"{ESPRESSIF}/openocd-esp32/*/openocd-esp32")


def default_port():
    return os.environ.get("ESP32_PORT")


def build_dir(board):
    return os.path.join(REPO, "build", board, "esp-idf_build")


def chip(board):
    """IDF target of a built board (esp32, esp32s3...), from its sdkconfig."""
    with open(os.path.join(build_dir(board), "sdkconfig")) as f:
        m = re.search(r'^CONFIG_IDF_TARGET="(.+)"$', f.read(), re.M)
    return m.group(1)


def elf(board):
    return os.path.join(build_dir(board), "ardupilot.elf")


def tool(chip_name, name):
    """Path of a toolchain binary, e.g. tool('esp32s3', 'nm')."""
    return os.path.join(toolchain_dir(), f"xtensa-{chip_name}-elf-{name}")


def reset(port, chip_name="auto"):
    """Hard reset through esptool (also leaves ROM download mode)."""
    cmd = ["esptool", "-p", port, "read-mac"]
    if chip_name != "auto":
        cmd[1:1] = ["--chip", chip_name]
    subprocess.run(cmd, capture_output=True, timeout=60, check=True)


class OpenOCD:
    """Tcl-port client; start=True launches OpenOCD for the built-in USB JTAG and stops it on close."""

    def __init__(self, host="localhost", port=6666, start=False, board_cfg="board/esp32s3-builtin.cfg"):
        self.proc = None
        if start:
            d = openocd_dir()
            self.proc = subprocess.Popen([f"{d}/bin/openocd", "-s", f"{d}/share/openocd/scripts", "-f", board_cfg],
                                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        end = time.time() + 15
        while True:
            try:
                self.sock = socket.create_connection((host, port))
                break
            except OSError:
                if time.time() > end:
                    self.close()
                    raise SystemExit("cannot reach OpenOCD's Tcl port")
                time.sleep(0.5)

    def cmd(self, text):
        self.sock.sendall(text.encode() + TCL_END)
        buf = b""
        while not buf.endswith(TCL_END):
            chunk = self.sock.recv(4096)
            if not chunk:
                raise ConnectionError("OpenOCD closed the connection")
            buf += chunk
        return buf[:-1].decode(errors="replace").strip()

    def close(self):
        if getattr(self, "sock", None):
            self.sock.close()
        if self.proc:
            self.proc.terminate()
            self.proc.wait(timeout=10)

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()
