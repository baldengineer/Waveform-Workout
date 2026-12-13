"""Offline fixture for rehearsing the complete sequence and report generation."""

import math
from types import SimpleNamespace

from .scope_adapter import Trace
from .trainer import DRIFT_A_HZ, DRIFT_BEATS


class SimulatedBench:
    def __init__(self, fault=None):
        self.powered = False
        self.armed = False
        self.fault = fault
        self.settings = dict(mode='shape', shape='sine', amp='1Vpp', freq='1kHz', dc='250mV',
                             xy='0deg', trig='rare-pulse', oled_addr='0x3D')
        self.smu = SimulatedSupply(self)
        self.scope = SimulatedScope(self)
        self.trainer = SimulatedTrainer(self)


class SimulatedSupply:
    idn = 'SIMULATED Keithley 2450'

    def __init__(self, bench):
        self.bench = bench
        self.configured = False

    def configure(self, voltage_v, current_limit_a, terminals):
        assert (voltage_v, current_limit_a, terminals) == (5.0, .020, 'FRON')
        self.off()
        self.configured = True

    def enable(self):
        assert self.configured and self.bench.armed
        self.bench.powered = True

    def measure(self):
        assert self.bench.powered
        tripped = self.bench.fault == 'compliance'
        if tripped:
            self.off()
        return SimpleNamespace(voltage_v=.25 if tripped else 5.0,
                               current_a=.020 if tripped else .006, in_compliance=tripped)

    def off(self):
        self.bench.powered = False
        self.configured = False


class SimulatedScope:
    idn = 'SIMULATED eight-channel scope'

    def __init__(self, bench):
        self.bench = bench

    def configure(self):
        self.bench.armed = False

    def arm_startup(self):
        assert not self.bench.powered
        self.bench.armed = True

    def output_range(self, volts_per_div, center_v):
        assert volts_per_div > 0

    def read_startup(self):
        assert self.bench.armed and self.bench.powered
        self.bench.armed = False
        traces = self.capture(.01)
        n = len(traces[1].volts)
        for trace in traces.values():
            trace.volts[:n//5] = [0.]*(n//5)
        return traces

    def capture(self, time_per_div_s):
        n = 10000 if time_per_div_s >= .02 else 2500
        dt = 10*time_per_div_s/n
        s = self.bench.settings
        a = [0.0]*n
        b = a.copy()
        vdd = 3.65 if self.bench.fault == 'vdd' else 3.447
        selector = vdd
        if self.bench.powered and not self.bench.trainer.reset_held:
            amp = {'200mVpp': .2, '500mVpp': .5, '1Vpp': 1}[s['amp']]
            xy = 'drift0.1' if s['xy'] == 'drift' else s['xy']
            beat = DRIFT_BEATS.get(xy)
            if s['mode'] == 'xy':
                hz = DRIFT_A_HZ if beat else 1000
            else:
                hz = {'100Hz': 100, '1kHz': 1000, '10kHz': 10000}[s['freq']]
            for i in range(n):
                t = (i+0.37)*dt + .000027
                p = (t*hz) % 1
                if s['mode'] == 'trig':
                    group = int(t/1e-4) % 3
                    us = t*1e6 % 100
                    a[i] = vdd if us < (10,40,80)[group] else 0
                    b[i] = vdd if group == 0 and us < 10 else 0
                    selector = 0
                elif s['mode'] == 'dc':
                    a[i] = b[i] = {'250mV': .25, '500mV': .5, '1V': 1}[s['dc']]
                elif s['mode'] == 'xy':
                    angle = t * beat if beat else int(xy.removesuffix('deg'))/360
                    a[i] = .75 + amp/2*math.sin(2*math.pi*p)
                    b[i] = .75 + amp/2*math.sin(2*math.pi*(p+angle))
                else:
                    level = math.sin(2*math.pi*p)
                    if s['shape'] == 'square':
                        level = 1 if p < .5 else -1
                    elif s['shape'] == 'triangle':
                        level = 2/math.pi*math.asin(level)
                    a[i] = b[i] = .75 + amp*level/2
        else:
            selector = 0
        buffer_a = a.copy()
        if self.bench.fault == 'open-b':
            b = [0.]*n
        levels = [5., 4.78, 4.78, vdd, a, b, buffer_a, selector]
        if not self.bench.powered:
            levels = [0.]*8
        return {ch: Trace(dt, -0.2*n*dt, level if isinstance(level, list) else [level]*n)
                for ch, level in enumerate(levels, 1)}

    def capture_marker(self):
        n, dt = 10000, 50e-9
        traces = self.capture(.00005)
        result = {ch: Trace(dt, -.0002, [t.volts[0]]*n) for ch,t in traces.items()}
        for i in range(n):
            tick = i - 4000
            period, within = divmod(tick, 2000)
            short = self.bench.settings['trig'] == 'rare-pulse'
            width = 1000 if period != 0 else (40 if short else 0)
            result[5].volts[i] = 3.447 if within < width else 0.
            result[6].volts[i] = 3.447 if 0 <= tick < 200 else 0.
        return result

    def capture_marker_interval(self):
        n, dt = 100000, 2.5e-6
        base = self.capture(.0001)
        result = {ch: Trace(dt, -.025, [t.volts[0]]*n) for ch,t in base.items()}
        for i in range(n):
            tick = i-10000
            slot, within = divmod(tick, 40)
            marked = slot % 1000 == 0
            short = self.bench.settings['trig'] == 'rare-pulse'
            high = within == 0 and short if marked else within < 20
            result[5].volts[i] = 3.447 if high else 0.
            result[6].volts[i] = 3.447 if marked and within < 4 else 0.
        return result


class SimulatedTrainer:
    port = 'SIM'
    serial_number = 'SIM-ONLY'

    def __init__(self, bench):
        self.bench = bench
        self.reset_held = False

    def __enter__(self):
        assert self.bench.powered
        return self

    def __exit__(self, *args):
        pass

    def snapshot(self):
        return self.bench.settings.copy()

    def command(self, command):
        return '0x3D\n1 device(s) found on J6' if command == 'i2c_scan' else 'SIMULATED kernel'

    def apply(self, changes):
        assert self.bench.powered
        self.bench.settings.update(changes)

    def restore(self, saved):
        self.apply(saved)
