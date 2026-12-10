"""Run from the project root with python -m scripts.bringup."""

import argparse
from contextlib import ExitStack, closing
import json
from pathlib import Path
import sys

from .sequence import Evidence, run_sequence


def bench_config(path):
    config = json.loads(path.read_text(encoding='utf-8-sig'))
    for key in ('smu', 'scope', 'board'):
        if not isinstance(config.get(key), str) or not config[key].strip() or '<' in config[key]:
            raise ValueError(f'Set {key} in {path}')
    if config['smu'].casefold() == config['scope'].casefold():
        raise ValueError('Supply and scope require distinct VISA resources')
    return config


def simulate(args, evidence):
    from .simulation import SimulatedBench
    bench = SimulatedBench(args.fault)
    bench.trainer.reset_held = args.profile == 'first-power'
    opener = None if bench.trainer.reset_held else lambda: bench.trainer
    run_sequence(evidence, bench.smu, bench.scope, opener, qt_address=args.qt_address)


def live(args, evidence, config):
    import pyvisa
    from .keithley2450 import Keithley2450
    from .scope_adapter import create_scope
    opener = program = None
    if args.command == 'go':
        from .trainer import flash_trainer, inspect_image, open_trainer
        import serial.tools.list_ports  # check host dependency before switching the output on
        def opener():
            return open_trainer(port=config.get('port'), serial_number=config.get('trainer_serial'))
        if args.flash_build:
            evidence.report['requested_image'] = inspect_image(args.flash_build)
            evidence.save()
            def program():
                return flash_trainer(args.flash_build, probe_serial=config.get('probe_serial'))

    with ExitStack() as stack:
        manager = stack.enter_context(closing(pyvisa.ResourceManager(config.get('visa_backend', ''))))
        def connect(key):
            resource = manager.open_resource(config[key], open_timeout=5000)
            stack.callback(resource.close)
            resource.timeout = 5000
            resource.write_termination = '\n'
            # SOCKET resources lack a VISA end-of-message signal for ASCII replies.
            if config[key].upper().endswith('::SOCKET'):
                resource.read_termination = '\n'
            return resource
        smu = stack.enter_context(Keithley2450(connect('smu')))
        scope = create_scope(connect('scope'))
        run_sequence(evidence, smu, scope, opener, program, getattr(args, 'qt_address', None))


def discover(backend):
    import pyvisa
    from serial.tools import list_ports
    with closing(pyvisa.ResourceManager(backend)) as manager:
        print('VISA resources (LAN instruments may require their explicit address)')
        for name in manager.list_resources():
            print(' ', name)
    print('Serial ports')
    for port in list_ports.comports():
        print(f'  {port.device}  {port.description}  {port.serial_number or ""}')


def main(argv=None):
    parser = argparse.ArgumentParser(description='Waveform Workout Rev 1 bench runner')
    cmds = parser.add_subparsers(dest='command', required=True)
    inventory = cmds.add_parser('discover', help='list locally visible VISA and serial resources')
    inventory.add_argument('--visa-backend', default='')
    sim = cmds.add_parser('simulate', help='exercise the sequence offline')
    sim.add_argument('--profile', choices=('first-power', 'go'), default='go')
    sim.add_argument('--fault', choices=('compliance', 'vdd', 'open-b'))
    first = cmds.add_parser('first-power', help='energize an isolated board with RESET held')
    go = cmds.add_parser('go', help='energize and exercise a rail-qualified trainer')
    go.add_argument('--flash-build', type=Path, metavar='DIR',
                    help='program and verify this trainer build through J3 before testing')
    for command in (first, go):
        command.add_argument('config', type=Path, help='local bench JSON')
    for command in (sim, first, go):
        command.add_argument('--out', type=Path, default=Path('report/bringup'))
    for command in (sim, go):
        command.add_argument('--qt-address', type=lambda s: int(s, 0), metavar='0x3D',
                             help='require a fitted low-current J6 accessory to ACK this address')
    args = parser.parse_args(argv)
    if getattr(args, 'qt_address', None) is not None and (
        not 8 <= args.qt_address <= 0x77 or getattr(args, 'profile', None) == 'first-power'
    ):
        parser.error('--qt-address requires the go profile and a 7-bit address from 0x08 to 0x77')
    if args.command == 'discover':
        discover(args.visa_backend)
        return 0

    offline = args.command == 'simulate'
    config = {} if offline else bench_config(args.config)
    e = Evidence(args.out, offline, args.profile if offline else args.command, config.get('board', 'SIM'))
    print(f'Report directory: {e.directory.resolve()}', flush=True)
    code = 0
    try:
        if offline:
            simulate(args, e)
        else:
            live(args, e, config)
        e.report['status'] = 'PASS'
    except (Exception, KeyboardInterrupt) as exc:
        e.report.update(status='FAIL', error=f'{type(exc).__name__}: {exc}')
        print(e.report['error'], file=sys.stderr, flush=True)
        code = 1
    finally:
        e.save()
    print(('SIMULATED ' if offline else '') + e.report['status'], flush=True)
    return code


if __name__ == '__main__':
    sys.exit(main())
