"""Exercise the scope driver through a message-based resource, without VISA hardware."""

from pathlib import Path
import sys
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import scope_adapter as driver


class ScopeResource:
    def __init__(self, idn="TEKTRONIX,MSO58B,B000001,CF:91.1CT FV:2.0"):
        self.idn = idn
        self.writes = []
        self.blocks = []
        self.short_block = False
        self.ignore_termination = False
        self.sample_code = -105
        self.marker_present = False
        self.sample_rate_override = None
        self.values = {
            "*OPC": "1", "*ESR": "0", "WFMOUTPRE:XUNIT": '"s"', "WFMOUTPRE:YUNIT": '"V"',
            "WFMOUTPRE:BN_FMT": "RI", "WFMOUTPRE:BYT_OR": "MSB",
            "WFMOUTPRE:NR_PT": str(driver.RECORD_LENGTH), "WFMOUTPRE:XINCR": "0.000001",
            "WFMOUTPRE:XZERO": "0.0000001", "WFMOUTPRE:PT_OFF": "2000",
            "WFMOUTPRE:YMULT": "0.001", "WFMOUTPRE:YOFF": "-100", "WFMOUTPRE:YZERO": "1.5",
        }
        for ch in driver.CHANNELS:
            self.values[f"CH{ch}:PROBE:GAIN"] = "1.0" if ch in (2, 5) else "0.1"
            self.values[f"CH{ch}:TERMINATION"] = "50"
            self.values[f"CH{ch}:CLIPPING"] = "0"

    def write(self, message):
        self.writes.append(message)
        if message == "*CLS":
            return
        key, arg = message.split(" ", 1)
        if key.endswith(":TERMINATION") and self.ignore_termination:
            return
        self.values[key] = {"ON": "1", "OFF": "0", "STOP": "0", "RUN": "1"}.get(arg, arg)
        if message == "ACQUIRE:STATE RUN":
            self.values["ACQUIRE:NUMACQ"] = "0"
            self.values["TRIGGER:STATE"] = "READY"
            if self.marker_present and self.values["TRIGGER:A:EDGE:SOURCE"] == "CH6":
                self.trigger()
        elif key == "HORIZONTAL:MODE:SAMPLERATE" and self.sample_rate_override:
            self.values[key] = str(self.sample_rate_override)
        elif key == "HORIZONTAL:MODE:RECORDLENGTH":
            self.values["WFMOUTPRE:NR_PT"] = arg
        elif message == "TRIGGER FORCE":
            self.trigger()

    def trigger(self):
        self.values.update({"ACQUIRE:STATE": "0", "ACQUIRE:NUMACQ": "1", "TRIGGER:STATE": "SAVE"})

    def query(self, message):
        if message == "*IDN?":
            return self.idn
        return self.values[message.removesuffix("?")]

    def query_binary_values(self, message, datatype, is_big_endian):
        self.blocks.append((message, datatype, is_big_endian, self.values["DATA:SOURCE"]))
        return [self.sample_code] * (int(self.values["WFMOUTPRE:NR_PT"]) - int(self.short_block))


class ScopeTests(unittest.TestCase):
    def setUp(self):
        self.resource = ScopeResource()
        self.scope = driver.create_scope(self.resource)

    def test_wrong_model_is_query_only(self):
        resource = ScopeResource("TEKTRONIX,MSO64B,serial,version")
        with self.assertRaisesRegex(ValueError, "Unsupported"):
            driver.create_scope(resource)
        self.assertEqual(resource.writes, [])

    def test_probe_mapping_and_same_record_signed_scaling(self):
        self.scope.configure()
        self.assertEqual(self.resource.values["CH1:PROBEFUNC:EXTDBATTEN"], "0")
        self.assertEqual(self.resource.values["CH2:PROBEFUNC:EXTDBATTEN"], "20")
        self.assertEqual(self.resource.values["CH5:PROBEFUNC:EXTDBATTEN"], "0")
        traces = self.scope.capture(1e-3)
        self.assertEqual(self.resource.writes.count("ACQUIRE:STATE RUN"), 1)
        self.assertEqual(self.resource.writes.count("TRIGGER FORCE"), 1)
        self.assertEqual(self.resource.blocks, [("CURVE?", "h", True, f"CH{i}") for i in range(1, 9)])
        self.assertEqual(set(traces), set(range(1, 9)))
        self.assertAlmostEqual(traces[4].volts[0], 1.495)
        self.assertAlmostEqual(traces[4].t0_s, 0.1e-6 - 2000e-6)

    def test_bad_termination_or_wrong_bnc_probe_rejected(self):
        self.resource.ignore_termination = True
        with self.assertRaisesRegex(RuntimeError, "TERMINATION"):
            self.scope.configure()
        self.resource.ignore_termination = False
        self.resource.values["CH5:PROBE:GAIN"] = "0.1"
        with self.assertRaisesRegex(RuntimeError, "probe gain"):
            self.scope.configure()
        self.assertNotIn("ACQUIRE:STATE RUN", self.resource.writes)

    def test_missing_edge_times_out_without_forcing_startup(self):
        self.scope.configure()
        self.scope.arm_startup()
        with patch.object(driver, "WAIT_SECONDS", 0):
            with self.assertRaisesRegex(TimeoutError, "complete"):
                self.scope.read_startup()
        self.assertEqual(self.resource.writes[-1], "ACQUIRE:STATE STOP")
        self.assertNotIn("TRIGGER FORCE", self.resource.writes)
        self.assertEqual(self.resource.blocks, [])

    def test_hardware_trigger_and_short_transfer(self):
        self.scope.configure()
        self.scope.arm_startup()
        with self.assertRaisesRegex(RuntimeError, "idle"):
            self.scope.capture(1e-3)
        self.resource.trigger()
        self.resource.short_block = True
        with self.assertRaisesRegex(RuntimeError, "Short CH1"):
            self.scope.read_startup()
        self.assertNotIn("TRIGGER FORCE", self.resource.writes)

    def test_stopped_without_acquisition_rejects_stale_data(self):
        self.scope.configure()
        self.scope.arm_startup()
        self.resource.values["ACQUIRE:STATE"] = "0"
        with self.assertRaisesRegex(RuntimeError, "NUMACQ"):
            self.scope.read_startup()
        self.assertEqual(self.resource.blocks, [])

    def test_marker_captures_real_edge_and_next_capture_restores_vdd_trigger(self):
        self.scope.configure()
        self.resource.marker_present = True
        self.scope.capture_marker()
        self.assertEqual(self.resource.values["HORIZONTAL:POSITION"], "40")
        self.assertEqual(self.resource.values["TRIGGER:A:EDGE:SOURCE"], "CH6")
        self.assertEqual(float(self.resource.values["HORIZONTAL:MODE:SAMPLERATE"]), 20e6)
        self.assertNotIn("TRIGGER FORCE", self.resource.writes)
        self.scope.capture(1e-4)
        self.assertEqual(self.resource.values["TRIGGER:A:EDGE:SOURCE"], "CH4")
        self.assertEqual(self.resource.values["HORIZONTAL:POSITION"], "20")

    def test_no_marker_or_bad_timebase_cannot_pass(self):
        self.scope.configure()
        with patch.object(driver, "WAIT_SECONDS", 0):
            with self.assertRaises(TimeoutError):
                self.scope.capture_marker()
        self.assertEqual(self.resource.blocks, [])
        self.assertNotIn("TRIGGER FORCE", self.resource.writes)
        self.resource.sample_rate_override = 1e3
        with self.assertRaisesRegex(RuntimeError, "sample rate"):
            self.scope.capture(1e-4)

    def test_marker_interval_allows_rate_rounding_and_restores_short_record(self):
        self.scope.configure()
        self.resource.marker_present = True
        self.resource.sample_rate_override = 500_000
        self.resource.values["WFMOUTPRE:XINCR"] = "2e-6"
        traces = self.scope.capture_marker_interval()
        self.assertEqual(len(traces), 8)
        self.assertTrue(all(len(trace.volts) == 100_000 for trace in traces.values()))
        self.assertAlmostEqual(len(traces[1].volts) * traces[1].dt_s, 0.200)
        self.assertEqual(self.resource.values["HORIZONTAL:POSITION"], "10")
        self.assertEqual(self.resource.values["TRIGGER:A:EDGE:SOURCE"], "CH6")
        self.assertNotIn("TRIGGER FORCE", self.resource.writes)
        self.resource.sample_rate_override = None
        short = self.scope.capture(0.001)
        self.assertEqual(len(short[1].volts), driver.RECORD_LENGTH)
        self.assertEqual(self.resource.values["DATA:STOP"], str(driver.RECORD_LENGTH))

    def test_small_output_range_preserves_rails_and_rejects_adc_clipping(self):
        self.scope.configure()
        self.scope.output_range(0.05, 0.75)
        for channel in (5, 6, 7):
            self.assertEqual(self.resource.values[f"CH{channel}:OFFSET"], "0.75")
            self.assertEqual(self.resource.values[f"CH{channel}:SCALE"], "0.05")
        self.assertEqual(self.resource.values["CH4:SCALE"], "0.5")
        self.resource.values["CH5:CLIPPING"] = "1"
        with self.assertRaisesRegex(RuntimeError, "CH5 ADC clipped"):
            self.scope.capture(1e-3)
        self.resource.values["CH5:CLIPPING"] = "0"
        self.resource.sample_code = 32767
        with self.assertRaisesRegex(RuntimeError, "CH1 waveform reached"):
            self.scope.capture(1e-3)


if __name__ == "__main__":
    unittest.main()
