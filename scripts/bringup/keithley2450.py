"""Two-wire battery-input fixture for the Rev 1 trainer. Requires native 2450 SCPI."""

from dataclasses import dataclass
import math


@dataclass(frozen=True)
class Reading:
    voltage_v: float
    current_a: float
    in_compliance: bool


class Keithley2450:
    """Own the output inside a with-block. The caller owns the VISA resource."""

    def __init__(self, resource):
        self.resource = resource
        self.idn = ""
        self._active = False
        self._configured = False
        self._enabled = False
        self._fill_once = False

    def _query(self, command):
        return self.resource.query(command).strip()

    def _expect(self, command, *values):
        reply = self._query(command).strip('"').upper()
        if reply not in values:
            raise RuntimeError(f"2450 returned {reply!r} for {command}, expected {values}")

    def _check_errors(self):
        reply = self._query(":SYST:ERR?")
        if int(reply.split(",", 1)[0]) != 0:
            raise RuntimeError(f"2450 instrument error {reply}")

    def __enter__(self):
        if self._active:
            raise RuntimeError("2450 session is already active")
        self.resource.timeout = 3000  # PyVISA milliseconds
        self.idn = self._query("*IDN?")
        fields = [field.strip().upper() for field in self.idn.split(",")]
        if (len(fields) < 4 or not fields[0].startswith("KEITHLEY")
                or fields[1] not in ("MODEL 2450", "2450")):
            raise RuntimeError(f"Expected a Keithley Model 2450, received {self.idn!r}")
        self._expect("*LANG?", "SCPI")
        self._active = True
        try:
            self.resource.write(":ABOR")
            self.off()
            self._check_errors()
            trigger_state = self._query(":TRIG:STAT?").partition(";")[0].upper()
            if trigger_state not in ("IDLE", "EMPTY", "ABORTED", "BUILDING"):
                raise RuntimeError(f"2450 trigger model remains in state {trigger_state}")
        except BaseException:
            self.__exit__(None, None, None)
            raise
        return self

    def __exit__(self, exc_type, exc_value, traceback):
        try:
            self.off()
        finally:
            self._active = False

    def off(self):
        """Request and verify OFF. Any later enable requires fresh configuration."""
        if not self._active:
            raise RuntimeError("Use 'with Keithley2450(resource)' first")
        self._configured = False
        self._enabled = False
        try:
            self.resource.write(":OUTP OFF")
            self._expect("*OPC?", "1")
            self._expect(":OUTP?", "0")
        except Exception as error:
            # Even if the read stream is desynchronized, issue another OFF write.
            try:
                self.resource.write(":OUTP OFF")
            finally:
                raise RuntimeError(
                    "2450 output OFF unconfirmed. Check the front-panel OUTPUT."
                ) from error

    def configure(self, voltage_v, current_limit_a, terminals="FRON"):
        self.off()
        if not (0 < voltage_v <= 5.0 and 0 < current_limit_a <= 0.020):
            raise ValueError("Rev 1 fixture requires 0 < V <= 5.0 and 0 < I <= 0.020 A")
        location = terminals.upper()
        if location == "FRONT":
            location = "FRON"
        if location not in ("FRON", "REAR"):
            raise ValueError("2450 terminals must be FRON or REAR")
        protection = self._query(":SOUR:VOLT:PROT?").upper()
        if protection != "NONE":
            if not protection.startswith("PROT") or not protection[4:].isdigit():
                raise RuntimeError(f"2450 returned unknown voltage protection {protection!r}")
            if voltage_v > int(protection[4:]):
                raise RuntimeError(f"2450 {protection} protection is below {voltage_v} V")
        # The input has bulk capacitance. Fix the current range so low idle
        # current cannot cause autoranging to temporarily clamp later load steps.
        for command in (
            f":ROUT:TERM {location}",
            ":SOUR:FUNC VOLT",
            ":OUTP:VOLT:SMOD HIMP",
            ':SENS:FUNC "CURR"',
            ":SENS:CURR:UNIT AMP",
            ":SENS:CURR:RSEN OFF",
            ":SENS:CURR:REL:STAT OFF",
            ":SENS:CURR:AVER:STAT OFF",
            ":CALC:CURR:MATH:STAT OFF",
            ":SENS:CURR:AZER:STAT ON",
            ":SENS:CURR:NPLC 1",
            ":SENS:COUN 1",
            ":SOUR:VOLT 0",
            ":SOUR:VOLT:RANG 20",
            ":SOUR:VOLT:HIGH:CAP ON",
            ":SOUR:VOLT:DEL:AUTO ON",
            ":SOUR:VOLT:READ:BACK ON",
            ":SENS:CURR:RANG:AUTO ON",
            f":SOUR:VOLT:ILIM {current_limit_a:.9g}",
            ":SENS:CURR:RANG 0.1",
            f":SOUR:VOLT {voltage_v:.9g}",
            ":FORM:DATA ASC",
            ":FORM:ASC:PREC 9",
        ):
            self.resource.write(command)
        self._expect("*OPC?", "1")
        self._check_errors()
        self._expect(":OUTP?", "0")
        terminal_readback = self._query(":ROUT:TERM?").upper()
        if terminal_readback == "FRONT":
            terminal_readback = "FRON"
        if terminal_readback != location:
            raise RuntimeError(f"2450 selected terminals {terminal_readback}, expected {location}")
        self._expect(":SOUR:FUNC?", "VOLT", "VOLT:DC")
        self._expect(":SENS:FUNC?", "CURR", "CURR:DC")
        self._expect(":SENS:CURR:RSEN?", "0")
        self._expect(":SENS:CURR:UNIT?", "AMP")
        self._expect(":SENS:CURR:REL:STAT?", "0")
        self._expect(":CALC:CURR:MATH:STAT?", "0")
        self._expect(":SOUR:VOLT:READ:BACK?", "1")
        self._expect(":SOUR:VOLT:HIGH:CAP?", "1")
        self._expect(":OUTP:VOLT:SMOD?", "HIMP", "HIMPEDANCE")
        fill_mode = self._query(':TRAC:FILL:MODE? "defbuffer1"').upper()
        if fill_mode not in ("ONCE", "CONT", "CONTINUOUS"):
            raise RuntimeError(f"2450 returned unknown buffer fill mode {fill_mode!r}")
        self._fill_once = fill_mode == "ONCE"
        for command, requested in (
            (":SOUR:VOLT?", voltage_v), (":SOUR:VOLT:ILIM?", current_limit_a)
        ):
            actual = float(self._query(command))
            if not math.isclose(actual, requested, rel_tol=1e-6):
                raise RuntimeError(f"2450 {command} returned {actual}, expected {requested}")
        self._configured = True

    def enable(self):
        if not self._configured:
            raise RuntimeError("Configure and verify the 2450 before enabling output")
        self._configured = False
        try:
            self.resource.write(":OUTP ON")
            self._expect("*OPC?", "1")
            self._check_errors()
            self._expect(":OUTP?", "1")
            self._enabled = True
        except BaseException:
            self.off()
            raise

    def measure(self):
        """Return a fresh terminal reading. Compliance immediately turns output off."""
        if not self._enabled:
            raise RuntimeError("2450 output must be enabled before measuring")
        try:
            if self._fill_once:
                used = int(self._query(':TRAC:ACT? "defbuffer1"'))
                capacity = int(self._query(':TRAC:POIN? "defbuffer1"'))
                if used >= capacity:
                    raise RuntimeError("2450 defbuffer1 is full. Save its data and clear it.")
            values = self._query(':READ? "defbuffer1", SOUR, READ, SOURSTAT').split(",")
            voltage, current, status_text = values
            voltage_v, current_a = float(voltage), float(current)
            status_number = float(status_text)
            if not status_number.is_integer() or not 0 <= status_number <= 255:
                raise RuntimeError(f"2450 invalid source status {status_text!r}")
            status = int(status_number)
            # Source status bits in the 2450 reference manual, section 14.
            readback_and_output = (1 << 3) | (1 << 7)
            ovp_overtemp_or_remote_sense = (1 << 2) | (1 << 4) | (1 << 6)
            if (status & ovp_overtemp_or_remote_sense
                    or status & readback_and_output != readback_and_output):
                raise RuntimeError(f"2450 source status {status} invalid for a two-wire live reading")
            if not (abs(voltage_v) < 1e30 and abs(current_a) < 1e30):
                raise RuntimeError(f"2450 invalid or overrange reading {values!r}")
            limited = bool(status & 32)
            if limited:
                self.off()
            return Reading(voltage_v, current_a, limited)
        except BaseException:
            if self._enabled:
                self.off()
            raise
