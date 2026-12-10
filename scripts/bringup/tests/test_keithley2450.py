import unittest

from scripts.bringup.keithley2450 import Keithley2450, Reading


class VisaSession:
    """Offline SCPI transcript with a programmable instrument response."""

    def __init__(self):
        self.writes = []
        self.settings = {}
        self.replies = {
            "*IDN?": "KEITHLEY INSTRUMENTS,MODEL 2450,123456,1.7.14",
            "*LANG?": "SCPI",
            "*OPC?": "1",
            ":SYST:ERR?": '0,"No error"',
            ":TRIG:STAT?": "IDLE;IDLE;0",
            ":SOUR:VOLT:PROT?": "NONE",
            ':TRAC:FILL:MODE? "defbuffer1"': "CONT",
            ':READ? "defbuffer1", SOUR, READ, SOURSTAT': "4.997,0.0123,136",
        }

    def write(self, command):
        self.writes.append(command)
        name, sep, value = command.partition(" ")
        if sep:
            self.settings[name] = {"ON": "1", "OFF": "0"}.get(value, value)

    def query(self, command):
        if command in self.replies:
            reply = self.replies[command]
            if isinstance(reply, Exception):
                raise reply
            return reply
        return self.settings[command.removesuffix("?")]


class TestKeithley2450(unittest.TestCase):
    def setUp(self):
        self.visa = VisaSession()
        self.smu = Keithley2450(self.visa)

    def test_configure_off_then_measure_and_exit_off(self):
        with self.smu as smu:
            smu.configure(5.0, 0.02)
            self.assertEqual(self.visa.settings[":OUTP"], "0")
            self.assertEqual(self.visa.settings[":SOUR:VOLT:ILIM"], "0.02")
            self.assertEqual(self.visa.settings[":SOUR:VOLT:READ:BACK"], "1")
            self.assertEqual(self.visa.settings[":SENS:CURR:RSEN"], "0")
            self.assertEqual(self.visa.settings[":OUTP:VOLT:SMOD"], "HIMP")
            self.assertEqual(self.visa.settings[":SENS:CURR:REL:STAT"], "0")
            self.assertEqual(self.visa.settings[":CALC:CURR:MATH:STAT"], "0")
            smu.enable()
            self.assertEqual(smu.measure(), Reading(4.997, 0.0123, False))
        self.assertEqual(self.visa.settings[":OUTP"], "0")

    def test_wrong_identity_or_language_rejects_writes(self):
        for command, value in (("*IDN?", "KEITHLEY,MODEL 2460,1,1"),
                               ("*LANG?", "SCPI2400"), ("*LANG?", "TSP")):
            with self.subTest(value=value):
                visa = VisaSession()
                visa.replies[command] = value
                with self.assertRaises(RuntimeError), Keithley2450(visa):
                    self.fail("Unexpected session")
                self.assertEqual(visa.writes, [])

    def test_invalid_limit_or_voltage_never_arms(self):
        with self.smu as smu:
            for voltage, limit in ((5.001, 0.02), (5, 0.021), (-5, 0.02),
                                   (5, 0), (float("nan"), 0.02)):
                with self.subTest(voltage=voltage, limit=limit):
                    with self.assertRaises(ValueError):
                        smu.configure(voltage, limit)
                    with self.assertRaises(RuntimeError):
                        smu.enable()
            self.assertNotIn(":OUTP ON", self.visa.writes)

    def test_previous_trigger_model_must_stop(self):
        self.visa.replies[":TRIG:STAT?"] = "RUNNING;RUNNING;3"
        with self.assertRaisesRegex(RuntimeError, "RUNNING"), self.smu:
            self.fail("Unexpected session")
        self.assertEqual(self.visa.writes[0], ":ABOR")
        self.assertEqual(self.visa.settings[":OUTP"], "0")

    def test_refuse_readback_mismatch(self):
        self.visa.replies[":SOUR:VOLT:ILIM?"] = "0.1"
        with self.smu as smu:
            with self.assertRaisesRegex(RuntimeError, "ILIM"):
                smu.configure(5, 0.02)
            with self.assertRaises(RuntimeError):
                smu.enable()
        self.assertNotIn(":OUTP ON", self.visa.writes)

    def test_preexisting_lower_voltage_protection_is_preserved(self):
        self.visa.replies[":SOUR:VOLT:PROT?"] = "PROT2"
        with self.smu as smu:
            with self.assertRaisesRegex(RuntimeError, "PROT2"):
                smu.configure(5, 0.02)
        self.assertNotIn(":SOUR:VOLT:PROT", self.visa.settings)
        self.assertNotIn(":OUTP ON", self.visa.writes)

    def test_full_one_shot_buffer_rejects_stale_readings(self):
        self.visa.replies[':TRAC:FILL:MODE? "defbuffer1"'] = "ONCE"
        self.visa.replies[':TRAC:ACT? "defbuffer1"'] = "10"
        self.visa.replies[':TRAC:POIN? "defbuffer1"'] = "10"
        with self.smu as smu:
            smu.configure(5, 0.02)
            smu.enable()
            with self.assertRaisesRegex(RuntimeError, "defbuffer1 is full"):
                smu.measure()
            self.assertEqual(self.visa.settings[":OUTP"], "0")

    def test_compliance_reports_actual_values_and_disables(self):
        self.visa.replies[':READ? "defbuffer1", SOUR, READ, SOURSTAT'] = "0.4,0.02,168"
        with self.smu as smu:
            smu.configure(5, 0.02)
            smu.enable()
            self.assertEqual(smu.measure(), Reading(0.4, 0.02, True))
            self.assertEqual(self.visa.settings[":OUTP"], "0")
            with self.assertRaises(RuntimeError):
                smu.enable()

    def test_failed_measurement_disables_even_if_caller_catches_error(self):
        for reply in (TimeoutError(), "5,0,128", "5,9.91e37,136", "nan,0,136", "garbage"):
            with self.subTest(reply=reply), self.smu as smu:
                self.visa.replies[':READ? "defbuffer1", SOUR, READ, SOURSTAT'] = reply
                smu.configure(5, 0.02)
                smu.enable()
                with self.assertRaises((TimeoutError, ValueError, RuntimeError)):
                    smu.measure()
                self.assertEqual(self.visa.settings[":OUTP"], "0")

    def test_interlock_refusing_output_aborts(self):
        with self.smu as smu:
            smu.configure(5, 0.02)
            self.visa.replies[":SYST:ERR?"] = '5074,"Output voltage limited by interlock"'
            with self.assertRaisesRegex(RuntimeError, "interlock"):
                smu.enable()
            self.assertEqual(self.visa.settings[":OUTP"], "0")

    def test_unconfirmed_off_is_visible_even_during_other_failure(self):
        with self.assertRaisesRegex(RuntimeError, "OFF unconfirmed"), self.smu as smu:
            smu.configure(5, 0.02)
            smu.enable()
            self.visa.replies[":OUTP?"] = TimeoutError()
            raise RuntimeError("scope capture failed")
        self.assertEqual(self.visa.writes[-1], ":OUTP OFF")
