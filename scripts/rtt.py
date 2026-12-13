"""Open the Waveform Workout RTT shell or run one command through J-Link."""

import argparse
from contextlib import contextmanager
import os
from pathlib import Path
import shutil
import socket
import subprocess
import sys
import tempfile
import time


PROMPT = b"trainer:~$ "


def commander():
    found = shutil.which("JLink.exe") or shutil.which("JLinkExe")
    if found:
        return found
    root = Path(os.environ.get("ProgramFiles", r"C:\Program Files")) / "SEGGER"
    for folder in [root / "JLink", *sorted(root.glob("JLink_V*"), reverse=True)]:
        if (folder / "JLink.exe").is_file():
            return folder / "JLink.exe"
    raise FileNotFoundError("Install SEGGER J-Link Commander or add it to PATH.")


@contextmanager
def open_rtt(serial):
    # Use a private port so an existing debug session cannot receive our input.
    with socket.socket() as reserve:
        reserve.bind(("127.0.0.1", 0))
        address = reserve.getsockname()

    # The STM32L072CB connect sequence can reset the trainer. Attach to
    # the running core and search its 20 KiB SRAM for the RTT control block.
    args = [commander(), "-NoGui", "1", "-Device", "Cortex-M0+", "-If", "SWD",
            "-Speed", "4000", "-AutoConnect", "0", "-ExitOnError", "1",
            "-RTTTelnetPort", str(address[1])]
    if serial is not None:
        args.extend(["-USB", str(serial)])
    with tempfile.TemporaryFile() as log, subprocess.Popen(
        args, stdin=subprocess.PIPE, stdout=log, stderr=subprocess.STDOUT,
        creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
    ) as probe:
        try:
            probe.stdin.write(b"exec DisableAutoUpdateFW\n"
                              b"exec SetRTTSearchRanges 0x20000000 0x5000\nconnect\n")
            probe.stdin.flush()
            deadline = time.monotonic() + 8
            while probe.poll() is None and time.monotonic() < deadline:
                try:
                    sock = socket.create_connection(address, timeout=0.3)
                except OSError:
                    time.sleep(0.1)
                    continue
                with sock:
                    sync(sock, deadline)
                    yield sock
                    return
            raise ConnectionError("Cannot open J-Link. Check the probe and close RTT Viewer.")
        finally:
            if probe.poll() is None:
                try:
                    probe.stdin.write(b"exit\n")
                    probe.stdin.close()
                    probe.wait(timeout=3)
                except (BrokenPipeError, subprocess.TimeoutExpired):
                    probe.terminate()
            if probe.wait() != 0:
                log.seek(0)
                print(log.read().decode(errors="replace").strip(), file=sys.stderr)


def sync(sock, deadline):
    # Drain the SEGGER banner and any old output. Ctrl+U clears a partial line.
    data = b""
    requested = False
    while time.monotonic() < deadline:
        try:
            chunk = sock.recv(4096)
        except socket.timeout:
            if requested and data.endswith(PROMPT):
                return
            sock.sendall(b"\x15\r")
            requested = True
            data = b""
            continue
        if not chunk:
            raise ConnectionError("J-Link disconnected during startup.")
        data = (data + chunk)[-len(PROMPT):]
    raise TimeoutError("No trainer prompt. Check board power and RTT firmware.")


def command(sock, line):
    # The 64-byte RTT down ring reserves one empty slot. Leave room for CR.
    if not line.isascii() or not line.isprintable() or len(line) > 62:
        raise ValueError("Use at most 62 printable ASCII characters per command.")
    wire = line.encode("ascii")
    sock.sendall(wire + b"\r")
    deadline = time.monotonic() + 5
    reply = bytearray()
    while time.monotonic() < deadline:
        try:
            chunk = sock.recv(4096)
        except socket.timeout:
            continue
        if not chunk:
            raise ConnectionError("J-Link disconnected.")
        reply.extend(chunk)
        if reply.endswith(b"\r\n" + PROMPT):
            echo = wire + b"\r\n"
            if not reply.startswith(echo):
                raise ConnectionError("Unexpected command echo. Check the trainer state.")
            body = reply[len(echo):-len(PROMPT)]
            return body.decode(errors="replace").replace("\r\n", "\n").rstrip()
    raise TimeoutError("No reply from the trainer. Check the connection before retrying.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--serial", type=int, help="J-Link probe serial number")
    parser.add_argument("command", nargs="*", help="omit for an interactive shell")
    args = parser.parse_args()
    with open_rtt(args.serial) as sock:
        if args.command:
            print(command(sock, " ".join(args.command)))
            return
        while True:
            line = input(PROMPT.decode()).strip()
            if line == "exit":
                return
            if line:
                try:
                    print(command(sock, line))
                except ValueError as error:
                    print(error, file=sys.stderr)


if __name__ == "__main__":
    try:
        main()
    except (EOFError, KeyboardInterrupt):
        print()
    except (OSError, ValueError) as error:
        sys.exit(f"RTT: {error}")
