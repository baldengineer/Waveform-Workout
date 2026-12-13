import gzip
import math
import tempfile
import unittest
from contextlib import redirect_stdout
from io import StringIO
from pathlib import Path
from unittest.mock import Mock

from scripts.bringup import screens
from scripts.bringup.scope_adapter import Trace
from scripts.bringup.sequence import Evidence, exercises, run_sequence
from scripts.bringup.simulation import SimulatedBench


class SequenceTests(unittest.TestCase):
    def test_drift_screen_accepts_blue_val_3_and_distinguishes_slower_presets(self):
        bench = SimulatedBench()
        bench.powered = True
        _, settings, scale, check = next(stage for stage in exercises() if stage[0] == 'xy-drift')
        self.assertEqual(settings['xy'], 'drift0.5')
        bench.settings.update(settings)
        measured = check(bench.scope.capture(scale))
        self.assertAlmostEqual(measured['A_hz'], 1002.004, delta=.001)
        self.assertAlmostEqual(measured['B_hz'], 1002.506, delta=.001)
        self.assertAlmostEqual(measured['B_minus_A_hz'], .502, delta=.001)
        for slower in ('drift0.1', 'drift0.3'):
            bench.settings['xy'] = slower
            with self.assertRaisesRegex(screens.ScreenFailure, 'B minus A'):
                check(bench.scope.capture(scale))

    def test_faults_deenergize_and_block_programming(self):
        for fault in ('compliance', 'vdd'):
            with self.subTest(fault=fault), tempfile.TemporaryDirectory() as out, redirect_stdout(StringIO()):
                e = Evidence(out, True, 'go', 'test')
                bench = SimulatedBench(fault)
                program = Mock()
                with self.assertRaises(screens.ScreenFailure):
                    run_sequence(e, bench.smu, bench.scope, lambda: bench.trainer, program)
                self.assertFalse(bench.powered)
                self.assertTrue(e.report['output_off_verified'])
                self.assertFalse(program.called)
                self.assertTrue(e.report['smu_samples'])
                if fault == 'vdd':
                    stage = e.report['stages'][-1]
                    self.assertEqual(stage['status'], 'FAIL')
                    with gzip.open(e.directory/stage['trace'], 'rt') as trace:
                        self.assertIn('TP7_VDD', trace.readline())

    def test_open_output_keeps_original_settings_on_disk(self):
        with tempfile.TemporaryDirectory() as out, redirect_stdout(StringIO()):
            e = Evidence(out, True, 'go', 'test')
            bench = SimulatedBench('open-b')
            bench.settings.update(mode='dc', dc='1V')
            with self.assertRaisesRegex(screens.ScreenFailure, 'CH6 Vpp'):
                run_sequence(e, bench.smu, bench.scope, lambda: bench.trainer)
            self.assertEqual(e.report['original_settings']['mode'], 'dc')
            self.assertFalse(e.report['settings_restored'])
            self.assertFalse(bench.powered)
            self.assertTrue(Path(e.directory, 'report.json').is_file())

    def test_backpowered_fixture_never_enables_output(self):
        with tempfile.TemporaryDirectory() as out, redirect_stdout(StringIO()):
            e = Evidence(out, True, 'first-power', 'test')
            bench = SimulatedBench()
            traces = bench.scope.capture(.001)
            traces[4].volts[0] = 1.5
            bench.scope.capture = Mock(return_value=traces)
            bench.smu.enable = Mock()
            with self.assertRaisesRegex(screens.ScreenFailure, 'TP7_VDD off peak'):
                run_sequence(e, bench.smu, bench.scope)
            bench.smu.enable.assert_not_called()

    def test_phase_uses_all_dac_steps_with_different_channel_offsets(self):
        n = 10000
        dt = 1e-6
        traces = {ch: Trace(dt, 0, [3.447]*n) for ch in (4, 8)}
        for ch, offset, phase in ((5, .001, 0), (6, -.001, 12), (7, -.001, 0)):
            values = [0.75+offset+.5*math.sin(2*math.pi*(math.floor(i*dt*48000)+phase)/48)
                      for i in range(n)]
            traces[ch] = Trace(dt, 0, values)
        metrics = screens.waveform(traces, 1000, phase=90)
        self.assertAlmostEqual(metrics['CH6']['lead_deg'], 90, delta=.2)
        self.assertAlmostEqual(metrics['CH7']['lead_deg'], 0, delta=.2)

    def test_wrong_marker_interval_and_unmarked_missing_slot_fail(self):
        bench = SimulatedBench()
        bench.powered = True
        bench.settings.update(mode='trig', trig='missing')
        traces = bench.scope.capture_marker_interval()
        traces[6].volts[30000:30004] = [3.447]*4
        with self.assertRaisesRegex(screens.ScreenFailure, 'marker interval'):
            screens.marker_interval(traces)
        traces = bench.scope.capture_marker()
        traces[5].volts[4010:4050] = [3.447]*40
        with self.assertRaisesRegex(screens.ScreenFailure, 'missing slot'):
            screens.marker_screen(traces, True)
