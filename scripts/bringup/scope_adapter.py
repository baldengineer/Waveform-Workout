"""Eight-channel waveform acquisition for Tektronix MSO58, MSO58B and MSO68B.

Commands and waveform scaling follow Tektronix programmer manual 077-1305-26.
The caller owns the open PyVISA message-based resource and its timeout.
"""

from dataclasses import dataclass
import math
import time


CHANNELS = range(1, 9)
RECORD_LENGTH = 10_000
TRIGGER_LEVEL = 1.5
WAIT_SECONDS = 5.0


@dataclass(frozen=True)
class Trace:
    dt_s: float
    t0_s: float
    volts: list[float]


def create_scope(visa_resource):
    idn = visa_resource.query("*IDN?").strip()
    fields = [part.strip().upper() for part in idn.split(",")]
    if len(fields) < 2 or fields[0] != "TEKTRONIX" or fields[1] not in {
        "MSO58", "MSO58B", "MSO68B"
    }:
        raise ValueError(f"Unsupported eight-channel scope: {idn!r}")
    return TekScope(visa_resource, idn)


class TekScope:
    def __init__(self, resource, idn):
        self.io = resource
        self.idn = idn
        self._configured = False
        self._startup_armed = False

    def _ask(self, command):
        return self.io.query(command + "?").strip().strip('"').upper()

    def _number(self, command):
        value = float(self._ask(command))
        if not math.isfinite(value) or abs(value) >= 1e30:
            raise RuntimeError(f"Invalid scope response to {command}?: {value}")
        return value

    def _check_setting(self, command, expected):
        if isinstance(expected, str):
            actual = self._ask(command)
            matches = actual == expected
        else:
            actual = self._number(command)
            matches = math.isclose(actual, expected, rel_tol=0.005, abs_tol=1e-9)
        if not matches:
            raise RuntimeError(f"Scope {command} read {actual}, expected {expected}")

    def _errors(self, operation):
        esr = int(self._ask("*ESR"))
        if esr & 0x3c:
            raise RuntimeError(f"Scope {operation}: ESR {esr}, {self.io.query('ALLEV?').strip()}")

    def configure(self):
        """Stop acquisition and establish the fixed trainer probe map."""
        self._configured = False
        self._startup_armed = False
        self.io.write("*CLS")
        for command in (
            "HEADER OFF", "VERBOSE ON", "DESE 255", "ACQUIRE:STATE STOP",
            "ACTONEVENT:ENABLE 0", "FASTACQ:STATE OFF",
            "HORIZONTAL:FASTFRAME:STATE OFF", "ACQUIRE:MODE SAMPLE",
            "ACQUIRE:STOPAFTER SEQUENCE", "ACQUIRE:SEQUENCE:NUMSEQUENCE 1",
            "HORIZONTAL:MODE MANUAL", "HORIZONTAL:MODE:MANUAL:CONFIGURE HORIZONTALSCALE",
            "HORIZONTAL:DELAY:MODE OFF", "HORIZONTAL:POSITION 20",
            "TRIGGER:B:STATE OFF", "TRIGGER:A:TYPE EDGE", "TRIGGER:A:MODE NORMAL",
            "TRIGGER:A:HOLDOFF:BY TIME", "TRIGGER:A:HOLDOFF:TIME 2E-6",
        ):
            self.io.write(command)

        for channel in CHANNELS:
            prefix = f"CH{channel}"
            self.io.write(f"SELECT:{prefix} ON")
            if self._number(f"{prefix}:TERMINATION") != 1_000_000:
                self.io.write(f"{prefix}:TERMINATION 1E6")
            self._check_setting(f"{prefix}:TERMINATION", 1_000_000)

            # Some passive probes identify their attenuation; plain BNC probes do not.
            # The hookup specifies actual 10x probes everywhere except the CH5 coax.
            self.io.write(f"{prefix}:PROBEFUNC:EXTDBATTEN 0")
            gain = self._number(f"{prefix}:PROBE:GAIN")
            expected_gain = 1.0 if channel == 5 else 0.1
            if math.isclose(gain, expected_gain, rel_tol=0.005):
                extra_db = 0
            elif channel != 5 and math.isclose(gain, 1.0, rel_tol=0.005):
                extra_db = 20
            else:
                raise RuntimeError(f"{prefix} probe gain {gain} contradicts the trainer hookup")
            self.io.write(f"{prefix}:PROBEFUNC:EXTDBATTEN {extra_db}")
            self._check_setting(f"{prefix}:PROBEFUNC:EXTDBATTEN", extra_db)
            self.io.write(f"{prefix}:BANDWIDTH 20E6")
            # The scope reports the realized bandwidth for the fitted probe.
            bandwidth = self._number(f"{prefix}:BANDWIDTH")
            if not 18e6 <= bandwidth <= 22e6:
                raise RuntimeError(f"{prefix} 20 MHz bandwidth limit read back {bandwidth} Hz")
            # Screen center near half the highest expected level leaves headroom
            # for ground, full supply, and the logic-level waveform exercises.
            scale, offset = (1.0, 2.0) if channel <= 3 else (0.5, 1.5)
            for setting, value in (("COUPLING", "DC"), ("INVERT", 0), ("SCALE", scale),
                                   ("OFFSET", offset), ("POSITION", 0), ("DESKEW", 0)):
                self.io.write(f"{prefix}:{setting} {value}")
                self._check_setting(f"{prefix}:{setting}", value)
            self._check_setting(f"SELECT:{prefix}", 1)

        for command in (
            "TRIGGER:A:EDGE:SOURCE CH4", "TRIGGER:A:EDGE:SLOPE RISE",
            "TRIGGER:A:EDGE:COUPLING DC", f"TRIGGER:A:LEVEL:CH4 {TRIGGER_LEVEL}",
            "DATA:SOURCE CH1", "DATA:ENCDG RIBINARY", "WFMOUTPRE:BYT_NR 2", "DATA:START 1",
        ):
            self.io.write(command)
        for command, expected in (
            ("TRIGGER:A:EDGE:SOURCE", "CH4"), ("TRIGGER:A:EDGE:SLOPE", "RISE"),
            ("TRIGGER:A:MODE", "NORMAL"), ("TRIGGER:A:LEVEL:CH4", TRIGGER_LEVEL),
            ("ACQUIRE:STOPAFTER", "SEQUENCE"), ("ACQUIRE:MODE", "SAMPLE"),
            ("TRIGGER:B:STATE", 0), ("ACQUIRE:SEQUENCE:NUMSEQUENCE", 1),
            ("FASTACQ:STATE", 0), ("HORIZONTAL:FASTFRAME:STATE", 0),
        ):
            self._check_setting(command, expected)
        self._errors("configuration")
        self._configured = True

    def output_range(self, volts_per_div, center_v):
        """Set A, B and buffered A scale and center in volts at the probe tip."""
        if not self._configured or self._startup_armed:
            raise RuntimeError("Scope must be configured and idle to change output ranges")
        if not math.isfinite(volts_per_div) or volts_per_div <= 0 or not math.isfinite(center_v):
            raise ValueError("Scope output range needs a finite positive scale and finite offset")
        for ch in (5, 6, 7):
            # Center on zero before selecting a narrower range. The old offset
            # can exceed the new range even when the requested offset fits.
            self.io.write(f"CH{ch}:OFFSET 0")
            self.io.write(f"CH{ch}:SCALE {volts_per_div}")
            self.io.write(f"CH{ch}:OFFSET {center_v}")
            self._check_setting(f"CH{ch}:SCALE", volts_per_div)
            self._check_setting(f"CH{ch}:OFFSET", center_v)
        self._errors("output vertical range")

    def _arm(self, time_per_div_s, source=4, pretrigger=20, record_length=RECORD_LENGTH):
        if not self._configured or self._startup_armed:
            raise RuntimeError("Scope must be configured and idle before a new acquisition")
        if not math.isfinite(time_per_div_s) or time_per_div_s <= 0:
            raise ValueError("Scope time per division must be positive and finite")
        self.io.write("ACQUIRE:STATE STOP")
        for command, value in (("TRIGGER:A:EDGE:SOURCE", f"CH{source}"),
                               (f"TRIGGER:A:LEVEL:CH{source}", TRIGGER_LEVEL),
                               ("HORIZONTAL:POSITION", pretrigger)):
            self.io.write(f"{command} {value}")
            self._check_setting(command, value)
        self.io.write(f"HORIZONTAL:MODE:RECORDLENGTH {record_length}")
        rate = record_length / (10 * time_per_div_s)
        self.io.write(f"HORIZONTAL:MODE:SAMPLERATE {rate:.12g}")
        self.io.write(f"DATA:STOP {record_length}")
        self._check_setting("HORIZONTAL:MODE:RECORDLENGTH", record_length)
        self._check_setting("DATA:STOP", record_length)
        self._check_setting("*OPC", 1)
        actual_rate = self._number("HORIZONTAL:MODE:SAMPLERATE")
        if not 0.8 * rate <= actual_rate <= 1.25 * rate:
            raise RuntimeError(f"Scope sample rate {actual_rate} Hz differs from request {rate} Hz")
        self._errors("timebase")
        self.io.write("ACQUIRE:STATE RUN")

    def _wait_ready(self):
        deadline = time.monotonic() + WAIT_SECONDS
        while time.monotonic() < deadline:
            state = self._ask("TRIGGER:STATE")
            if state == "READY":
                return
            if state == "TRIGGER" or (state == "SAVE" and self._ask("ACQUIRE:STATE") == "0"):
                self.io.write("ACQUIRE:STATE STOP")
                raise RuntimeError("CH4 triggered before the scope reported ready")
            time.sleep(0.02)
        self.io.write("ACQUIRE:STATE STOP")
        raise TimeoutError("Scope did not become ready for a trigger")

    def arm_startup(self):
        """Arm a normal rising-edge trigger on CH4 before switching on the SMU."""
        self._arm(0.01)
        self._wait_ready()
        self._startup_armed = True

    def read_startup(self):
        if not self._startup_armed:
            raise RuntimeError("Startup capture was not armed")
        self._startup_armed = False
        return self._finish()

    def capture(self, time_per_div_s):
        """Force one new, simultaneous capture of the settled board state."""
        self._arm(time_per_div_s)
        self._wait_ready()
        self.io.write("TRIGGER FORCE")
        return self._finish()

    def capture_marker(self):
        """Capture the next rising B marker, with preceding and following A pulses."""
        self._arm(50e-6, source=6, pretrigger=40)
        return self._finish()

    def capture_marker_interval(self):
        """Capture successive B markers in one long, hardware-triggered record."""
        record_length = 100_000
        self._arm(0.025, source=6, pretrigger=10, record_length=record_length)
        return self._finish(record_length)

    def _finish(self, record_length=RECORD_LENGTH):
        deadline = time.monotonic() + WAIT_SECONDS
        while self._ask("ACQUIRE:STATE") != "0":
            if time.monotonic() >= deadline:
                self.io.write("ACQUIRE:STATE STOP")
                raise TimeoutError("Scope did not complete the acquisition. Check the trigger source.")
            time.sleep(0.02)
        self._check_setting("ACQUIRE:NUMACQ", 1)
        self._errors("acquisition")
        traces = {channel: self._read_trace(channel, record_length) for channel in CHANNELS}
        self._errors("waveform transfer")
        return traces

    def _read_trace(self, channel, record_length):
        # CLIPPING? also checks the live input. Check the downloaded codes
        # separately for a stored sample at either signed transfer limit.
        if self._number(f"CH{channel}:CLIPPING") != 0:
            raise RuntimeError(f"CH{channel} ADC clipped: check its signal and vertical range")
        self.io.write(f"DATA:SOURCE CH{channel}")
        self._check_setting("DATA:SOURCE", f"CH{channel}")
        for setting, expected in (("XUNIT", "S"), ("YUNIT", "V"), ("BYT_NR", 2),
                                  ("BN_FMT", "RI"), ("BYT_OR", "MSB"), ("NR_PT", record_length)):
            self._check_setting(f"WFMOUTPRE:{setting}", expected)
        dt = self._number("WFMOUTPRE:XINCR")
        t0 = self._number("WFMOUTPRE:XZERO") - dt * self._number("WFMOUTPRE:PT_OFF")
        mult = self._number("WFMOUTPRE:YMULT")
        offset = self._number("WFMOUTPRE:YOFF")
        zero = self._number("WFMOUTPRE:YZERO")
        if dt <= 0 or mult <= 0:
            raise RuntimeError(f"Invalid CH{channel} waveform scale factors")
        codes = self.io.query_binary_values("CURVE?", datatype="h", is_big_endian=True)
        if len(codes) != record_length:
            raise RuntimeError(f"Short CH{channel} transfer: {len(codes)} of {record_length} points")
        if min(codes) == -32768 or max(codes) == 32767:
            raise RuntimeError(f"CH{channel} waveform reached a signed transfer limit")
        return Trace(dt, t0, [(code - offset) * mult + zero for code in codes])
