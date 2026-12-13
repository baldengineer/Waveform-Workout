"""Control the Waveform Workout USB shell and its optional ST-LINK flash step."""

from contextlib import contextmanager
import hashlib
import math
import os
from pathlib import Path
import re
import signal
import subprocess
import time


# Blue XY presets use one sine cycle per DMA table. Each period is samples × timer ticks.
DRIFT_A_HZ = 24_000_000 / (998 * 24)
DRIFT_BEATS = {
    "drift0.1": 24_000_000 / (958 * 25) - DRIFT_A_HZ,
    "drift0.3": 24_000_000 / (921 * 26) - DRIFT_A_HZ,
    "drift0.5": 24_000_000 / (855 * 28) - DRIFT_A_HZ,
}
VALUES = {
    "shape": ("sine", "square", "triangle"),
    "amp": ("200mVpp", "500mVpp", "1Vpp"),
    "freq": ("100Hz", "1kHz", "10kHz"),
    "dc": ("250mV", "500mV", "1V"),
    "xy": ("0deg", "90deg", "180deg", *DRIFT_BEATS),
    "trig": ("rare-pulse", "pulse-width", "missing"),
    "oled_addr": ("0x3C", "0x3D"),
    "mode": ("shape", "amp", "freq", "dc", "xy", "trig"),
}
ANSI = re.compile(rb"\x1b\[[0-?]*[ -/]*[@-~]")
PROMPT = b"trainer:~$ "


def _deadline(seconds):
    if not math.isfinite(seconds) or seconds <= 0:
        raise ValueError("Specify a positive, finite timeout")
    return time.monotonic() + seconds


def _validate(settings, *, complete=False):
    if complete and settings.keys() != VALUES.keys():
        raise ValueError(f"Incomplete trainer preset: {settings}")
    for key, value in settings.items():
        if key == "xy" and value == "drift":  # Alias and older EEPROM readbacks.
            continue
        if key not in VALUES or value not in VALUES[key]:
            raise ValueError(f"Unrecognized trainer setting {key} {value}")


def parse_snapshot(reply):
    saved = {}
    for line in reply.splitlines():
        words = line.strip().split()
        if words and words[0] in VALUES:
            if len(words) != 2 or words[0] in saved:
                raise ValueError(f"Ambiguous trainer reply: {line!r}")
            saved[words[0]] = words[1]
    _validate(saved, complete=True)
    return saved


def tuning_override(reply, field):
    """Return the temporary tuning line separately from the EEPROM preset."""
    prefix = {"freq": "freq_hz ", "xy": "drift "}[field]
    for line in reply.splitlines():
        if line.strip().startswith(prefix):
            return line.strip()
    return None


def apply_settings(command, changes):
    """Write differences over either shell, select the mode last and verify EEPROM."""
    _validate(changes)
    reply = command("trainer settings show")
    current = parse_snapshot(reply)
    clear = {key for key in ("freq", "xy") if key in changes and tuning_override(reply, key)}
    expected = {**current, **changes}
    saved = []
    for field in VALUES:
        value = expected[field]
        if value == current[field] and field not in clear:
            continue
        reply = command(f"trainer settings set {field} {value}")
        ack = f"Saved {field} {value}"
        if field == "oled_addr":
            ack += " for next boot"
        lines = {line.strip() for line in reply.splitlines()}
        if ack == "Saved xy drift" and "Saved xy drift0.1" in lines:
            expected["xy"] = "drift0.1"
            ack = "Saved xy drift0.1"
        if ack not in lines:
            raise RuntimeError(f"Trainer did not confirm {field}: {reply}")
        saved.append(ack)
    if changes:
        reply = command("trainer settings show")
        if parse_snapshot(reply) != expected:
            raise RuntimeError(f"EEPROM readback differs from requested preset {expected}")
        for key, label in (("freq", "frequency"), ("xy", "drift")):
            if key in changes and tuning_override(reply, key):
                raise RuntimeError(f"Temporary {label} still overrides the requested preset")
    return saved


class Trainer:
    def __init__(self, connection, serial_number):
        self._connection = connection
        self.port = connection.port
        self.serial_number = serial_number

    def command(self, command, timeout_s=3.0):
        """Send a single line and await the next complete shell prompt."""
        if not command.isascii():
            raise ValueError("Trainer commands must be ASCII")
        if any(ord(c) < 32 or ord(c) == 127 for c in command):
            raise ValueError("Trainer command must occupy one line")
        deadline = _deadline(timeout_s)
        self._connection.reset_input_buffer()
        wire = command.encode("ascii") + b"\r"
        if self._connection.write(wire) != len(wire):
            raise OSError("Incomplete USB command write")
        received = bytearray()
        while time.monotonic() < deadline:
            received.extend(self._connection.read(max(1, min(1024, self._connection.in_waiting))))
            if len(received) > 65536:
                raise RuntimeError("Trainer reply exceeded 64 KiB")
            clean = ANSI.sub(b"", received)
            if clean.endswith(PROMPT):
                return clean[:-len(PROMPT)].decode("utf-8", errors="replace").strip()
        raise TimeoutError(f"{self.port} did not return the trainer prompt for {command!r}")

    def snapshot(self):
        return parse_snapshot(self.command("trainer settings show"))

    def apply(self, changes):
        apply_settings(self.command, changes)

    def restore(self, saved):
        _validate(saved, complete=True)
        self.apply(saved)


def _candidate(ports, port, serial_number):
    matches = []
    for info in ports:
        if port and info.device.casefold() != port.casefold():
            continue
        if serial_number and (info.serial_number or "").casefold() != serial_number.casefold():
            continue
        # Windows often exposes only "USB Serial Device (COMx)". In that
        # case accept an explicit operator selection and confirm by protocol.
        product = (info.product or "").casefold()
        named = product == "waveform workout" or "waveform workout" in (info.description or "").casefold()
        selected = bool(port or serial_number)
        if named or (selected and info.vid is not None and info.pid is not None):
            matches.append(info)
    if len(matches) > 1:
        raise RuntimeError("Multiple trainer ports match. Select one by port or USB serial number.")
    return matches[0] if matches else None


@contextmanager
def open_trainer(port=None, serial_number=None, timeout_s=15.0):
    """Wait for a trainer to enumerate, identify its shell and yield its session."""
    import serial
    from serial.tools import list_ports

    deadline = _deadline(timeout_s)
    last_error = "no matching USB port"
    while time.monotonic() < deadline:
        info = _candidate(list_ports.comports(), port, serial_number)
        if info:
            try:
                connection = serial.Serial(info.device, 115200, timeout=0.1, write_timeout=0.5)
            except serial.SerialException as exc:
                last_error = str(exc)
            else:
                with connection:
                    trainer = Trainer(connection, info.serial_number)
                    try:
                        for query in ("", "trainer settings show"):
                            remaining = deadline - time.monotonic()
                            if remaining <= 0:
                                raise TimeoutError("Trainer discovery timed out")
                            reply = trainer.command(query, timeout_s=min(2.0, remaining))
                        parse_snapshot(reply)
                    except (serial.SerialException, TimeoutError, ValueError) as exc:
                        last_error = str(exc)
                    else:
                        yield trainer
                        return
        time.sleep(0.1)
    raise TimeoutError(f"Trainer discovery failed ({last_error}). Check USB data, BAT, "
                       "firmware and the selected port or USB serial number.")


def inspect_image(build_dir):
    """Check the target and firmware configuration before fixture power goes on."""
    build = Path(build_dir).resolve()
    zephyr = build / "zephyr"
    config = set((zephyr / ".config").read_text(encoding="utf-8").splitlines())
    required = {'CONFIG_BOARD="waveform_workout"', "CONFIG_SOC_STM32L072XX=y",
                "CONFIG_USB_DEVICE_STACK_NEXT=y", "CONFIG_SHELL=y",
                'CONFIG_SHELL_PROMPT_UART="trainer:~$ "', "# CONFIG_WORKOUT_FILTER_TEST is not set"}
    if not required <= config:
        raise ValueError("Build a current waveform_workout trainer with its USB shell. "
                         f"Missing settings: {sorted(required - config)}")
    if not (zephyr / "runners.yaml").is_file() or not (build / "CMakeCache.txt").is_file():
        raise ValueError(f"Missing west build metadata in {build}")
    cache = (build / "CMakeCache.txt").read_text(encoding="utf-8")
    zephyr_base = re.search(r"^ZEPHYR_BASE:[^=\n]+=(.+)$", cache, re.MULTILINE)
    if not zephyr_base:
        raise ValueError(f"Missing ZEPHYR_BASE in {build / 'CMakeCache.txt'}")
    # Pass the actual HEX file to west and disallow images targeting EEPROM,
    # option bytes or an address beyond the installed MCU's application flash.
    image = zephyr / "zephyr.hex"
    data = image.read_bytes()
    image_bytes = _check_hex(data)
    return {"build_dir": str(build), "zephyr_base": zephyr_base[1], "image": str(image),
            "image_bytes": image_bytes, "sha256": hashlib.sha256(data).hexdigest()}


def _check_hex(data):
    base = 0
    seen_vector = False
    eof = False
    image_bytes = 0
    for line in data.splitlines():
        if eof or not line.startswith(b":"):
            raise ValueError("Unexpected Intel HEX record")
        record = bytes.fromhex(line[1:].decode("ascii"))
        if len(record) < 5 or len(record) != record[0] + 5 or sum(record) % 256:
            raise ValueError("Invalid Intel HEX length or checksum")
        offset = int.from_bytes(record[1:3], "big")
        kind = record[3]
        payload = record[4:-1]
        if kind == 0:
            start = base + offset
            if not 0x08000000 <= start < start + len(payload) <= 0x08020000:
                raise ValueError("HEX contains data outside 128 KiB application flash")
            seen_vector |= start == 0x08000000 and len(payload) >= 8
            image_bytes += len(payload)
        elif kind == 4 and len(payload) == 2 and offset == 0:
            base = int.from_bytes(payload, "big") << 16
        elif kind == 1 and not payload and offset == 0:
            eof = True
        elif kind != 5 or len(payload) != 4 or offset != 0:
            raise ValueError(f"Unsupported Intel HEX record type {kind}")
    if not eof or not seen_vector:
        raise ValueError("Trainer HEX lacks an initial vector or end-of-file record")
    return image_bytes


def flash_trainer(build_dir, *, probe_serial=None, timeout_s=60.0):
    """Flash an explicitly requested image, check device ID/size, and verify it."""
    deadline = _deadline(timeout_s)
    info = inspect_image(build_dir)
    board_cfg = (Path(__file__).resolve().parents[2] / "firmware/boards/baldee/"
                 "waveform_workout/support/openocd.cfg")
    # Zephyr 4.5 passes this relative HEX name to OpenOCD from the build dir.
    cmd = ["west", "flash", "--no-rebuild", "-d", ".", "-r", "openocd", "--",
           "--file", "zephyr/zephyr.hex", "--config", str(board_cfg), "--verify"]
    if probe_serial:
        if not re.fullmatch(r"[0-9A-Za-z_-]+", probe_serial):
            raise ValueError("Invalid ST-LINK serial number")
        cmd.append(f"--cmd-pre-init=adapter serial {probe_serial}")
    # RM0376 DBG_IDCODE, STM32L072xx FLASHSIZE_BASE. Check before first erase.
    cmd.extend(["--cmd-pre-load=reset halt",
                "--cmd-pre-load=if {([stm32l0.cpu read_memory 0x40015800 32 1] & 0xfff) != 0x447"
                " || [stm32l0.cpu read_memory 0x1ff8007c 16 1] != 128} {error {Expected STM32L0 Cat.5 128KiB}}",
                "--cmd-pre-load=echo [format {Target UID words %08X %08X %08X}"
                " [stm32l0.cpu read_memory 0x1ff80050 32 1] [stm32l0.cpu read_memory 0x1ff80054 32 1]"
                " [stm32l0.cpu read_memory 0x1ff80064 32 1]]"])
    group = {"creationflags": subprocess.CREATE_NEW_PROCESS_GROUP} if os.name == "nt" else {"start_new_session": True}
    # west resolves its flash extension from this workspace even when the
    # selected build directory resides outside the workspace tree.
    env = {**os.environ, "ZEPHYR_BASE": info["zephyr_base"]}
    with subprocess.Popen(cmd, cwd=info["build_dir"], stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT, text=True, errors="replace", env=env, **group) as process:
        try:
            output, _ = process.communicate(timeout=max(0.1, deadline - time.monotonic()))
        except BaseException:
            # west launches OpenOCD as a child; cancel the entire flash job.
            if os.name == "nt":
                try:
                    subprocess.run(["taskkill", "/T", "/F", "/PID", str(process.pid)],
                                   capture_output=True, check=False, timeout=5.0)
                finally:
                    if process.poll() is None:
                        process.kill()
            else:
                try:
                    os.killpg(process.pid, signal.SIGKILL)
                except ProcessLookupError:
                    pass
            raise
    verified = re.search(r"(?im)^\s*verified (\d+) bytes", output)
    if process.returncode or not verified or int(verified[1]) != info["image_bytes"]:
        raise RuntimeError(f"Flash verify failed ({process.returncode}):\n{output[-5000:]}")
    return {**info, "verified": True, "log": output}
