"""Fixed-harness bring-up sequence shared by live and simulated benches."""

import csv
from contextlib import contextmanager
import gzip
import json
import re
import threading
import time
from datetime import datetime, timezone
from pathlib import Path
from statistics import fmean

from . import screens


class Evidence:
    def __init__(self, destination, simulated, profile, board):
        start = datetime.now(timezone.utc)
        prefix = 'SIM' if simulated else 'BENCH'
        self.directory = Path(destination) / f'{prefix}-{start:%Y%m%dT%H%M%S.%fZ}'
        self.directory.mkdir(parents=True, exist_ok=False)
        self.report = dict(started_utc=start.isoformat(), simulated=simulated, profile=profile,
                           board=board, status='INCOMPLETE', channels=screens.CHANNELS, stages=[])
        self.start = time.monotonic()
        self.save()

    def save(self):
        path = self.directory / 'report.json'
        tmp = self.directory / 'report.tmp'
        tmp.write_text(json.dumps(self.report, indent=2, allow_nan=False)+'\n', encoding='utf-8')
        # Dropbox/antivirus can briefly open the previous checkpoint without
        # FILE_SHARE_DELETE. Keep the new complete JSON on disk while retrying.
        deadline = time.monotonic()+2
        while True:
            try:
                tmp.replace(path)
                return
            except PermissionError:
                if time.monotonic() >= deadline:
                    raise
                time.sleep(.1)

    def capture(self, name, acquire, check, guard=None):
        stage = dict(name=name, t_s=time.monotonic()-self.start, status='FAIL')
        self.report['stages'].append(stage)
        aligned = False
        try:
            traces = acquire()
            screens.validate_record(traces)
            aligned = True
            stage['levels_v'] = {screens.CHANNELS[ch-1]: {
                'min': min(t.volts), 'mean': fmean(t.volts), 'max': max(t.volts)
            } for ch, t in traces.items()}
            stage['measurements'] = check(traces)
            if guard:
                guard.check()
            stage['status'] = 'PASS'
        except BaseException as exc:
            stage['error'] = str(exc)
            if guard:
                guard.shutdown()  # remove power before exporting failure evidence
            raise
        finally:
            if aligned:
                path = self.directory / (name + '.csv.gz')
                t = traces[1]
                with gzip.open(path, 'wt', encoding='utf-8', newline='', compresslevel=1) as f:
                    writer = csv.writer(f)
                    writer.writerow(['time_s', *screens.CHANNELS])
                    writer.writerows((t.t0_s+i*t.dt_s, *row) for i, row in enumerate(
                        zip(*(traces[ch].volts for ch in range(1, 9)))))
                stage['trace'] = path.name
            self.save()
        print(f'  PASS  {name}', flush=True)


class SupplyGuard:
    """One thread owns SMU reads while scope/serial/programmer I/O can block."""

    def __init__(self, smu, evidence):
        self.smu = smu
        self.evidence = evidence
        self.stop = threading.Event()
        self.error = None
        self.worker = None
        self.samples = self.evidence.report.setdefault('smu_samples', [])

    def sample(self):
        r = self.smu.measure()
        self.samples.append(dict(t_s=time.monotonic()-self.evidence.start, voltage_v=r.voltage_v,
                                 current_a=r.current_a, in_compliance=r.in_compliance))
        screens.require(not r.in_compliance, '2450 reached current compliance')
        screens.window('2450 terminal voltage (V)', r.voltage_v, 4.85, 5.15)
        screens.window('2450 current (A)', r.current_a, -0.00005, 0.020)

    def poll(self):
        try:
            while not self.stop.wait(0.15):
                self.sample()
        except BaseException as exc:
            self.error = exc
            try:
                self.smu.off()
            except Exception as off_exc:
                self.error = RuntimeError(f'{exc}. OFF verification failed: {off_exc}')

    def check(self):
        if self.error is not None:
            raise RuntimeError(f'Supply guard stopped the run: {self.error}') from self.error

    def start(self):
        self.evidence.report['output_off_verified'] = False
        self.smu.enable()
        self.sample()
        self.worker = threading.Thread(target=self.poll, name='2450-monitor')
        self.worker.start()

    def shutdown(self):
        self.stop.set()
        if self.worker is not None:
            self.worker.join()  # each adapter operation has a bounded VISA timeout
        self.evidence.report['output_off_verified'] = False
        self.smu.off()
        self.evidence.report['output_off_verified'] = True


def exercises():
    # Each row specifies all fields that affect its outputs regardless of prior EEPROM state.
    for shape, freq, amp, hz, vpp in (
        ('sine', '1kHz', '1Vpp', 1000, 1), ('sine', '100Hz', '1Vpp', 100, 1),
        ('sine', '10kHz', '1Vpp', 10000, 1), ('sine', '1kHz', '500mVpp', 1000, .5),
        ('sine', '1kHz', '200mVpp', 1000, .2), ('triangle', '1kHz', '1Vpp', 1000, 1),
        ('square', '1kHz', '1Vpp', 1000, 1),
    ):
        yield (f'{shape}-{freq}-{amp}', dict(shape=shape, freq=freq, amp=amp, mode='shape'),
               1/hz, lambda t, h=hz, v=vpp, s=shape: screens.waveform(t, h, v, s))
    for name, volts in (('250mV', .25), ('500mV', .5), ('1V', 1.0)):
        yield 'dc-'+name, dict(dc=name, mode='dc'), .001, lambda t, v=volts: screens.dc_screen(t, v)
    for degrees in (0, 90, 180):
        yield (f'xy-{degrees}', dict(amp='1Vpp', xy=f'{degrees}deg', mode='xy'), .001,
               lambda t, d=degrees: screens.waveform(t, 1000, phase=d))
    yield 'xy-drift', dict(amp='1Vpp', xy='drift0.5', mode='xy'), .020, screens.drift_screen
    yield ('trigger-width', dict(trig='pulse-width', mode='trig'), .0001, screens.trigger_widths)


def output_range(scope, settings):
    if settings['mode'] == 'trig':
        scope.output_range(.5, 1.5)
    elif settings['mode'] == 'dc':
        center = {'250mV': .25, '500mV': .5, '1V': 1}[settings['dc']]
        scope.output_range(.1, center)
    else:
        scale = {'200mVpp': .05, '500mVpp': .1, '1Vpp': .2}[settings['amp']]
        scope.output_range(scale, .75)


def discharge(e, scope, name):
    # JP1 and C11 are behind D11. With the source relay open the tail can be slow.
    start = time.monotonic()
    while True:
        time.sleep(.25)
        traces = scope.capture(.001)
        screens.validate_record(traces)
        elapsed = time.monotonic()-start
        try:
            screens.off_screen(traces)
        except screens.ScreenFailure:
            if elapsed < 20:
                continue
        e.report.setdefault('discharge_s', {})[name] = elapsed
        e.capture(name, lambda: traces, screens.off_screen)
        return


@contextmanager
def powered(e, smu, scope, prefix=''):
    guard = SupplyGuard(smu, e)
    smu.configure(5.0, .020, terminals='FRON')
    e.capture(prefix+'before-power', lambda: scope.capture(.001), screens.off_screen)
    try:
        scope.arm_startup()
        guard.start()
        e.capture(prefix+'cold-start', scope.read_startup, screens.startup_screen, guard)
        yield guard
    finally:
        guard.shutdown()
        e.save()
    guard.check()
    # Allow input and regulator capacitors to discharge. Never re-enable after failure.
    discharge(e, scope, prefix+'after-power')


def run_sequence(e, smu, scope, open_console=None, program=None, qt_address=None):
    e.report.update(smu_id=smu.idn, scope_id=scope.idn, source_v=5.0, current_limit_a=.020,
                    output_off_verified=False)
    scope.configure()
    with powered(e, smu, scope) as guard:
        def power_check(t):
            screens.rails(t)
            if open_console is None:
                screens.reset_screen(t)
        e.capture('settled-rails', lambda: scope.capture(.001), power_check, guard)
        if not open_console:
            return
        if program:
            guard.check()
            print('  Programming and verifying trainer image', flush=True)
            e.report['programming'] = program()
            e.save()
        guard.check()
        with open_console() as trainer:
            saved = trainer.snapshot()
            e.report.update(original_settings=saved, trainer_port=trainer.port,
                            trainer_serial=trainer.serial_number, settings_restored=False)
            e.save()  # recovery record before the first EEPROM write
            if qt_address is not None:
                reply = trainer.command('i2c_scan')
                e.report['qt_scan'] = reply
                addresses = re.findall(r'^0x([0-9a-fA-F]{2})\s*$', reply, re.M)
                screens.require(qt_address in [int(a, 16) for a in addresses] and
                                re.search(r'^\d+ device\(s\) found on J6\s*$', reply, re.M) and
                                'Could not' not in reply, f'J6 scan failed for {qt_address:#04x}: {reply}')
            def capture(name, changes, get_trace, check):
                guard.check()
                e.report['requested_preset'] = dict(stage=name, changes=changes)
                e.save()
                trainer.apply(changes)
                guard.check()
                output_range(scope, changes)
                def measure(t):
                    screens.rails(t)
                    return check(t)
                e.capture(name, get_trace, measure, guard)
            for name, changes, scale, check in exercises():
                capture(name, changes, lambda: scope.capture(scale), check)
            for name in ('rare-pulse', 'missing'):
                capture(name, dict(trig=name, mode='trig'), scope.capture_marker,
                        lambda t: screens.marker_screen(t, missing=name == 'missing'))
                capture(name+'-interval', dict(trig=name, mode='trig'), scope.capture_marker_interval,
                        screens.marker_interval)
            capture('save-xy90', dict(xy='90deg', mode='xy', amp='1Vpp'),
                    lambda: scope.capture(.001), lambda t: screens.waveform(t, 1000, phase=90))
            expected = trainer.snapshot()
            scope.output_range(.5, 1.5)

    with powered(e, smu, scope, 'reboot-') as guard:
        def playback(t):
            screens.rails(t)
            return screens.waveform(t, 1000, phase=90)
        # The physical outputs must be correct before sending any trainer command.
        scope.output_range(.2, .75)
        e.capture('restored-playback', lambda: scope.capture(.001), playback, guard)
        with open_console() as trainer:
            guard.check()
            screens.require(trainer.serial_number == e.report['trainer_serial'] and
                            trainer.snapshot() == expected, 'Trainer identity or preset changed on reboot')
            trainer.restore(saved)
            e.report['settings_restored'] = True
            scope.output_range(.5, 1.5)
