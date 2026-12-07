"""Check loopback listen and orderly shutdown for a staged dedicated-server run."""

import argparse
import json
import os
from pathlib import Path
import shutil
import signal
import socket
import subprocess
import time


def windows_affinity_probe(mask):
    if os.name != "nt":
        raise ValueError("The server affinity option requires Windows")
    import ctypes as c
    from ctypes import wintypes as w

    kernel = c.WinDLL("kernel32", use_last_error=True)
    kernel.GetCurrentProcess.restype = w.HANDLE
    kernel.SetProcessAffinityMask.argtypes = [w.HANDLE, c.c_size_t]
    kernel.OpenProcess.argtypes = [w.DWORD, w.BOOL, w.DWORD]
    kernel.OpenProcess.restype = w.HANDLE
    kernel.GetProcessAffinityMask.argtypes = [w.HANDLE, c.POINTER(c.c_size_t), c.POINTER(c.c_size_t)]
    kernel.CloseHandle.argtypes = [w.HANDLE]
    if not 0 < mask < (1 << (8 * c.sizeof(c.c_size_t))):
        raise ValueError("Invalid Windows process affinity mask")
    # A child inherits the runner's mask at creation.
    if not kernel.SetProcessAffinityMask(kernel.GetCurrentProcess(), mask):
        raise c.WinError(c.get_last_error())

    def read(pid):
        process = kernel.OpenProcess(0x1000, False, pid)  # PROCESS_QUERY_LIMITED_INFORMATION
        if not process:
            raise c.WinError(c.get_last_error())
        try:
            selected, available = c.c_size_t(), c.c_size_t()
            if not kernel.GetProcessAffinityMask(process, c.byref(selected), c.byref(available)):
                raise c.WinError(c.get_last_error())
            return selected.value
        finally:
            kernel.CloseHandle(process)

    return read


def run(directory, timeout, hold_seconds, affinity_mask=None, stop_file=None, pid_file=None):
    manifest = json.loads((directory / "fixture.json").read_text(encoding="utf-8"))
    binary = Path(manifest["binary"]["path"])
    config = manifest["config"]
    if config["gameServerBind"] != "127.0.0.1" or config["runQueryServer"] or config["runRconServer"]:
        raise ValueError("The smoke run requires loopback and disabled query/RCON")
    address = ("127.0.0.1", config["gameServerPort"])
    # Verify availability before launch without adding a game connection.
    with socket.socket() as probe:
        if os.name == "nt":
            probe.setsockopt(socket.SOL_SOCKET, socket.SO_EXCLUSIVEADDRUSE, 1)
        probe.bind(address)
    log = directory / "logs" / "starbound_server.log"
    if log.exists():
        raise ValueError("Create a fresh fixture directory for each smoke run")
    result = {"listen": False, "graceful_shutdown": False, "exit_code": None, "elapsed_seconds": None}
    started = time.monotonic()
    try:
        read_affinity = windows_affinity_probe(affinity_mask) if affinity_mask is not None else None
        with (directory / "console.log").open("xb") as console:
            child = subprocess.Popen(
                [str(binary), "-bootconfig", str(directory / "sbinit.config")],
                cwd=binary.parent, stdout=console, stderr=subprocess.STDOUT,
                creationflags=subprocess.CREATE_NEW_PROCESS_GROUP if os.name == "nt" else 0,
            )
            try:
                if read_affinity:
                    observed = read_affinity(child.pid)
                    result["affinity_mask_hex"] = f"{observed:X}"
                    if observed != affinity_mask:
                        raise ValueError("The server did not inherit the requested process affinity")
                if pid_file is not None:
                    with pid_file.open("x", encoding="ascii") as receipt:
                        print(child.pid, file=receipt)
                deadline = time.monotonic() + timeout
                while time.monotonic() < deadline and child.poll() is None:
                    marker = f"listening for incoming TCP connections on {address[0]}:{address[1]}"
                    if log.exists() and marker in log.read_text(encoding="utf-8", errors="replace"):
                        result["listen"] = True
                        break
                    time.sleep(0.25)
                if result["listen"] and hold_seconds and stop_file is not None:
                    deadline = time.monotonic() + hold_seconds
                    while child.poll() is None and not stop_file.exists() and time.monotonic() < deadline:
                        time.sleep(0.25)
                elif result["listen"] and hold_seconds and child.poll() is None:
                    try:
                        child.wait(timeout=hold_seconds)
                    except subprocess.TimeoutExpired:
                        pass
                if child.poll() is None:
                    child.send_signal(signal.CTRL_BREAK_EVENT if os.name == "nt" else signal.SIGINT)
                    child.wait(timeout=15)
            finally:
                if child.poll() is None:
                    child.kill()
                    child.wait(timeout=5)
                result["exit_code"] = child.returncode
                if log.exists():
                    text = log.read_text(encoding="utf-8", errors="replace")
                    result["graceful_shutdown"] = "Server shutdown gracefully" in text and child.returncode == 0
    except (OSError, subprocess.SubprocessError) as error:
        result["error"] = str(error)
    result["elapsed_seconds"] = round(time.monotonic() - started, 3)
    capture = directory / "storage" / "performance"
    if (capture / "capture.json").is_file():
        shutil.copy2(directory / "fixture.json", capture / "manifest.json")
    (directory / "smoke.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(result))
    return result["listen"] and result["graceful_shutdown"]


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("--timeout", type=float, default=45)
    parser.add_argument("--hold-seconds", type=float, default=0,
                        help="Leave the loopback listener up for a separate client run")
    parser.add_argument("--affinity-mask", type=lambda value: int(value, 16),
                        help="Apply a hexadecimal Windows process affinity mask at launch")
    parser.add_argument("--stop-file", type=Path, help="Shut down the staged server when this file appears")
    parser.add_argument("--pid-file", type=Path, help="Record the launched server PID for process sampling")
    args = parser.parse_args()
    if args.hold_seconds < 0:
        parser.error("Hold seconds must be non-negative")
    raise SystemExit(0 if run(args.directory.resolve(strict=True), args.timeout, args.hold_seconds,
                              args.affinity_mask, args.stop_file, args.pid_file) else 1)
