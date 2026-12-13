"""Firmware bench tests with an in-memory USB shell and Intel HEX fixture."""

import hashlib
from pathlib import Path
from types import SimpleNamespace
import unittest
from unittest.mock import MagicMock, patch

from scripts.bringup import trainer


SAVED = {"mode": "freq", "shape": "triangle", "amp": "500mVpp", "freq": "100Hz",
         "xy": "drift", "trig": "missing", "dc": "500mV", "oled_addr": "0x3D"}


class Shell:
    port = "COM12"

    def __init__(self):
        self.saved = SAVED.copy()
        self.commands = []
        self.rx = bytearray()
        self.drop_writes = False

    def reset_input_buffer(self):
        self.rx.clear()

    def write(self, raw):
        command = raw.decode().strip()
        self.commands.append(command)
        words = command.split()
        if words == ["trainer", "settings", "show"]:
            reply = "\r\n".join(f"{k} {v}" for k, v in self.saved.items())
        elif words[:3] == ["trainer", "settings", "set"]:
            key, value = words[3:]
            if not self.drop_writes:
                self.saved[key] = value
            reply = f"Saved {key} {value}" + (" for next boot" if key == "oled_addr" else "")
        else:
            reply = ""
        self.rx += f"{command}\r\n{reply}\r\n\x1b[32mtrainer:~$ \x1b[m".encode()
        return len(raw)

    @property
    def in_waiting(self):
        return min(7, len(self.rx))

    def read(self, count):
        chunk = self.rx[:count]
        del self.rx[:count]
        return chunk


class TrainerTest(unittest.TestCase):
    def test_xy_reselection_clears_only_temporary_drift(self):
        saved = "\n".join(f"{k} {v}" for k, v in {**SAVED, "xy": "drift0.3"}.items())
        saved += "\nfreq_hz 1234 (nominal 1234.060 Hz, temporary)"
        override = saved + "\ndrift 0.250 Hz (nominal 0.250 Hz, temporary)"
        send = MagicMock(side_effect=[override, "Saved xy drift0.3", saved])
        self.assertEqual(trainer.apply_settings(send, {"xy": "drift0.3"}), ["Saved xy drift0.3"])
        self.assertEqual(send.call_args_list[1].args, ("trainer settings set xy drift0.3",))
        send.side_effect = [override, "Saved xy drift0.3", override]
        with self.assertRaisesRegex(RuntimeError, "Temporary drift"):
            trainer.apply_settings(send, {"xy": "drift0.3"})

    def test_explicit_frequency_preset_clears_override_even_if_already_saved(self):
        saved = "\n".join(f"{k} {v}" for k, v in SAVED.items())
        override = saved + "\nfreq_hz 1234 (nominal 1234.060 Hz, temporary)"
        self.assertEqual(trainer.parse_snapshot(override), SAVED)
        send = MagicMock(side_effect=[override, "Saved freq 100Hz", saved])
        self.assertEqual(trainer.apply_settings(send, {"freq": "100Hz"}), ["Saved freq 100Hz"])
        self.assertEqual(send.call_args_list[1].args, ("trainer settings set freq 100Hz",))
        send.side_effect = [override, "Saved freq 100Hz", override]
        with self.assertRaisesRegex(RuntimeError, "Temporary frequency"):
            trainer.apply_settings(send, {"freq": "100Hz"})
        send.side_effect = [override, "Saved mode amp", override.replace("mode freq", "mode amp")]
        self.assertEqual(trainer.apply_settings(send, {"mode": "amp"}), ["Saved mode amp"])

    def test_snapshot_write_verify_and_restore(self):
        cdc = Shell()
        dut = trainer.Trainer(cdc, "ABC123")
        saved = dut.snapshot()
        self.assertEqual(saved, SAVED)
        dut.apply({"mode": "dc", "dc": "1V", "freq": "100Hz"})
        self.assertEqual(cdc.saved, {**SAVED, "mode": "dc", "dc": "1V"})
        self.assertEqual([q for q in cdc.commands if " set " in q],
                         ["trainer settings set dc 1V", "trainer settings set mode dc"])
        dut.restore(saved)
        self.assertEqual(cdc.saved, SAVED)

    def test_stale_eeprom_ack_and_bad_input(self):
        cdc = Shell()
        cdc.drop_writes = True
        dut = trainer.Trainer(cdc, None)
        with self.assertRaisesRegex(RuntimeError, "EEPROM readback"):
            dut.apply({"mode": "dc"})
        with self.assertRaises(ValueError):
            dut.restore({"freq": "100Hz"})
        with self.assertRaises(ValueError):
            dut.apply({"mode": "dc\nother"})
        with self.assertRaises(ValueError):
            trainer.parse_snapshot("\n".join(f"{k} {v}" for k, v in SAVED.items()) + "\nmode dc")

    def test_select_trainer_or_explicit_usb_port(self):
        def port(name, product, serial):
            return SimpleNamespace(device=name, product=product, description=None,
                                   serial_number=serial, vid=0x2fe3, pid=4)
        a = port("COM7", "Waveform Workout", "001A")
        b = port("COM8", None, "002B")
        self.assertEqual(trainer._candidate([a, b], None, None), a)
        self.assertIsNone(trainer._candidate([b], None, None))
        self.assertEqual(trainer._candidate([a, b], None, "002b"), b)
        self.assertEqual(trainer._candidate([a, b], "com8", None), b)
        self.assertIsNone(trainer._candidate([a, b], "COM8", "001A"))
        b.product = a.product
        with self.assertRaisesRegex(RuntimeError, "Multiple trainer"):
            trainer._candidate([a, b], None, None)


def hexline(kind, payload=b"", offset=0):
    value = bytes([len(payload)]) + offset.to_bytes(2, "big") + bytes([kind]) + payload
    return b":" + (value + bytes([-sum(value) % 256])).hex().upper().encode() + b"\n"


class FlashTest(unittest.TestCase):
    def setUp(self):
        self.build = Path("mock-trainer-build")
        self.config = MagicMock(return_value='CONFIG_BOARD="waveform_workout"\nCONFIG_SOC_STM32L072XX=y\n'
                                'CONFIG_USB_DEVICE_STACK_NEXT=y\nCONFIG_SHELL=y\n'
                                'CONFIG_SHELL_PROMPT_UART="trainer:~$ "\n'
                                '# CONFIG_WORKOUT_FILTER_TEST is not set\n'
                                'ZEPHYR_BASE:PATH=/workspace/deps/zephyr\n')
        self.hex = MagicMock(return_value=hexline(4, bytes.fromhex("0800")) +
                             hexline(0, bytes.fromhex("0020002009010008")) + hexline(1))
        for name, mock in [("read_text", self.config), ("is_file", MagicMock(return_value=True)),
                           ("read_bytes", self.hex)]:
            replacement = patch.object(Path, name, mock)
            replacement.start()
            self.addCleanup(replacement.stop)

    def test_preflight_target_and_image_range(self):
        self.assertEqual(trainer.inspect_image(self.build)["sha256"],
                         hashlib.sha256(self.hex.return_value).hexdigest())
        self.hex.return_value = hexline(4, bytes.fromhex("0808")) + hexline(0, bytes(range(8))) + hexline(1)
        with self.assertRaisesRegex(ValueError, "outside 128 KiB"):
            trainer.inspect_image(self.build)
        self.config.return_value = "CONFIG_WORKOUT_FILTER_TEST=y"
        with self.assertRaisesRegex(ValueError, "current waveform_workout"):
            trainer.inspect_image(self.build)

    @patch.object(trainer.subprocess, "Popen")
    def test_west_verifies_qualified_target_and_image(self, popen):
        process = MagicMock(returncode=0)
        popen.return_value.__enter__.return_value = process
        process.communicate.return_value = ("verified 8 bytes in 2.34s\n", None)
        report = trainer.flash_trainer(self.build, probe_serial="ABC123")
        self.assertTrue(report["verified"])
        cmd = popen.call_args.args[0]
        self.assertIn("--no-rebuild", cmd)
        self.assertIn("--verify", cmd)
        self.assertIn("--cmd-pre-init=adapter serial ABC123", cmd)
        self.assertTrue(any("0x447" in arg and "128" in arg for arg in cmd))
        self.assertEqual(popen.call_args.kwargs["env"]["ZEPHYR_BASE"], "/workspace/deps/zephyr")
        process.communicate.return_value = ("flashed", None)
        with self.assertRaisesRegex(RuntimeError, "Flash verify failed"):
            trainer.flash_trainer(self.build)


if __name__ == "__main__":
    unittest.main()
