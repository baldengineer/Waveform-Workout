"""Open the Waveform Workout RTT shell or run one command through J-Link."""

import argparse
from contextlib import contextmanager
from functools import partial
import os
from pathlib import Path
import shutil
import socket
import subprocess
import sys
import tempfile
import time


if __package__:
    from .bringup.trainer import PROMPT, VALUES, apply_settings, parse_snapshot, tuning_override
else:  # Direct launch with py scripts/rtt.py
    from bringup.trainer import PROMPT, VALUES, apply_settings, parse_snapshot, tuning_override


FREQ_MAX_HZ = 250_000


def settings_help():
    lines = [
        "Use show to read all settings, a field to read it, or a field and value to save it.",
        "Use freq to read the frequency or freq 10kHz to save a preset.",
        f"Use freq 1234 for temporary tuning (1-{FREQ_MAX_HZ} Hz) or freq preset to resume the saved preset.",
        "Use heartbeat to check D12, heartbeat off to stop the blink, or heartbeat on to resume it.",
        "Use xy drift0.1, xy drift0.3 or xy drift0.5 to save the blue XY settings.",
        "Use drift to read the XY beat (B minus A) or drift 0.25 to set it temporarily.",
        "Enter 0.05-20 Hz with up to three decimal places. Use drift preset to reset the beat.",
        "",
    ]
    for field in ("mode", *VALUES["mode"], "oled_addr"):
        lines.append(f"  {field:10} {'  '.join(VALUES[field])}")
    lines.append("\nThe OLED address takes effect on the next boot.")
    return "\n".join(lines)


def parse_command(line):
    """Validate shortcuts before opening J-Link. Keep raw Zephyr commands intact."""
    if not line or not line.isascii() or not line.isprintable() or not line.strip():
        raise ValueError("Enter a single line of printable ASCII.")
    name, *args = line.split()
    field = name.lower()
    if field == "show":
        if args:
            raise ValueError("Use show without arguments, or enter a field name.")
        return field, None
    if field not in VALUES:
        return line, None
    if not args:
        return field, None
    if len(args) == 1:
        if field == "xy" and args[0].lower() == "drift":
            return field, "drift"
        for value in VALUES[field]:
            if value.lower() == args[0].lower():
                return field, value
        if field == "freq":
            arg = args[0].lower()
            if arg == "preset" or (arg.isdecimal() and 1 <= int(arg) <= FREQ_MAX_HZ):
                return f"freq {arg}", None
            raise ValueError(
                f"Use freq with 100Hz, 1kHz, 10kHz, a whole number (1-{FREQ_MAX_HZ}) or preset."
            )
    raise ValueError(f"Use {field} alone or with one of {', '.join(VALUES[field])}.")


def execute(sock, name, value):
    send = partial(command, sock)
    if name == "show" or (name in VALUES and value is None):
        reply = send("trainer settings show")
        saved = parse_snapshot(reply)
        if name == "freq":
            return tuning_override(reply, "freq") or f"freq {saved['freq']}"
        return reply if name == "show" else f"{name} {saved[name]}"
    if name in VALUES:
        confirmations = apply_settings(send, {name: value})
        return confirmations[0] if confirmations else f"Unchanged {name} {value}"
    if name == "help":
        return f"{send('help')}\n\n{settings_help()}"
    return send(name)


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
    parser = argparse.ArgumentParser(description=__doc__, epilog=settings_help(),
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--serial", type=int, help="J-Link probe serial number")
    parser.add_argument("command", nargs="*", help="omit for an interactive shell")
    args = parser.parse_args()
    request = parse_command(" ".join(args.command)) if args.command else None
    with open_rtt(args.serial) as sock:
        if request:
            print(execute(sock, *request))
            return
        while True:
            line = input(PROMPT.decode()).strip()
            if line == "exit":
                return
            if line:
                try:
                    print(execute(sock, *parse_command(line)))
                except (ValueError, RuntimeError) as error:
                    print(error, file=sys.stderr)


if __name__ == "__main__":
    try:
        main()
    except (EOFError, KeyboardInterrupt):
        print()
    except (OSError, ValueError, RuntimeError) as error:
        sys.exit(f"RTT: {error}")
