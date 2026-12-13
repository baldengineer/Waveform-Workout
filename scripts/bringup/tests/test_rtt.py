"""Exercise the command-line and interactive RTT shortcuts without a probe."""

from contextlib import nullcontext, redirect_stderr, redirect_stdout
from io import StringIO
import unittest
from unittest.mock import Mock, patch

from scripts import rtt
from scripts.bringup.trainer import VALUES


SHOW = "trainer settings show"


class RttTest(unittest.TestCase):
    def setUp(self):
        self.saved = {field: choices[-1] for field, choices in VALUES.items()}
        self.lines = []
        self.open = Mock(return_value=nullcontext())
        self.send = Mock(side_effect=self.shell)

    def shell(self, sock, line):
        self.lines.append(line)
        if line == SHOW:
            return "\n".join(f"{key} {value}" for key, value in self.saved.items())
        if line == "kernel uptime":
            return "Uptime: 123 ms"
        self.assertTrue(line.startswith("trainer settings set "), line)
        field, value = line.split()[3:]
        self.saved[field] = value
        return f"Saved {field} {value}" + (" for next boot" if field == "oled_addr" else "")

    def cli(self, *args):
        out = StringIO()
        with patch.multiple(rtt, open_rtt=self.open, command=self.send):
            with patch("sys.argv", ["rtt.py", *args]), redirect_stdout(out), redirect_stderr(StringIO()):
                rtt.main()
        return out.getvalue().strip()

    def test_read_and_change_each_setting(self):
        for field, choices in VALUES.items():
            with self.subTest(field=field):
                self.assertEqual(self.cli(field), f"{field} {self.saved[field]}")
                for value in choices:
                    before = self.saved.copy()
                    self.lines.clear()
                    result = self.cli(field, value.lower())
                    suffix = " for next boot" if field == "oled_addr" else ""
                    self.assertEqual(result, f"Saved {field} {value}{suffix}")
                    self.assertEqual(self.saved, {**before, field: value})
                    self.assertEqual(self.lines, [SHOW, f"trainer settings set {field} {value}", SHOW])

    def test_unchanged_value_never_writes(self):
        self.cli("shape", self.saved["shape"])
        self.assertTrue(self.lines)
        self.assertEqual(set(self.lines), {SHOW})

    def test_temporary_frequency_commands_and_readback(self):
        saved = self.shell(None, SHOW)
        override = "freq_hz 250000 (nominal 250000.000 Hz, temporary)"
        reply = f"{saved}\n{override}"
        self.send.side_effect = ["low", "temporary", override, reply, reply, "restored", saved]
        self.assertEqual(self.cli("FREQ", "1"), "low")
        self.assertEqual(self.cli("freq", "10000"), "temporary")
        self.assertEqual(self.cli("freq", "250000"), override)
        self.assertEqual(self.cli("freq"), override)
        self.assertEqual(self.cli("show"), reply)
        self.assertEqual(self.cli("freq", "PRESET"), "restored")
        self.assertEqual(self.cli("freq"), "freq 10kHz")
        self.assertEqual([call.args[1] for call in self.send.call_args_list],
                         ["freq 1", "freq 10000", "freq 250000", SHOW, SHOW, "freq preset", SHOW])

    def test_heartbeat_passthrough(self):
        self.send.side_effect = ["heartbeat on", "heartbeat off", "heartbeat on"]
        self.assertEqual(self.cli("heartbeat"), "heartbeat on")
        self.assertEqual(self.cli("heartbeat", "off"), "heartbeat off")
        self.assertEqual(self.cli("heartbeat", "on"), "heartbeat on")
        self.assertEqual([call.args[1] for call in self.send.call_args_list],
                         ["heartbeat", "heartbeat off", "heartbeat on"])

    def test_xy_drift_passthrough_and_saved_setting(self):
        override = "drift 0.250 Hz (nominal 0.250 Hz, temporary)"
        reply = self.shell(None, SHOW) + "\n" + override
        self.send.side_effect = [override, override, reply, reply, "restored"]
        self.assertEqual(self.cli("drift", "0.25"), override)
        self.assertEqual(self.cli("drift"), override)
        self.assertEqual(self.cli("show"), reply)
        self.assertEqual(self.cli("xy"), "xy drift0.5")
        self.assertEqual(self.cli("drift", "preset"), "restored")
        self.assertEqual([call.args[1] for call in self.send.call_args_list],
                         ["drift 0.25", "drift", SHOW, SHOW, "drift preset"])

    def test_xy_drift_alias_on_current_and_older_firmware(self):
        saved = self.shell(None, SHOW)
        for name in ["drift0.1", "drift"]:
            reply = saved.replace("xy drift0.5", f"xy {name}")
            self.send.side_effect = [saved, f"Saved xy {name}", reply, reply]
            self.assertEqual(self.cli("xy", "DRIFT"), f"Saved xy {name}")
            self.assertEqual(self.cli("xy"), f"xy {name}")

    def test_reject_bad_input_before_opening_probe(self):
        for args in [("freq", "123Hz"), ("mode", "xy", "dc"), ("oled_addr", "0x80"),
                     ("freq", "0"), ("freq", "250001"), ("freq", "250kHz"),
                     ("freq", "-1"), ("freq", "1.5"),
                     ("show", "all"), ("freq", "1kHz\nshow")]:
            with self.subTest(args=args), self.assertRaises((ValueError, SystemExit)):
                self.cli(*args)
        self.open.assert_not_called()

    def test_help_lists_every_setting_offline(self):
        out = StringIO()
        with patch.object(rtt, "open_rtt", self.open), patch("sys.argv", ["rtt.py", "--help"]):
            with redirect_stdout(out), self.assertRaises(SystemExit) as result:
                rtt.main()
        self.assertEqual(result.exception.code, 0)
        self.open.assert_not_called()
        self.assertIn("freq 1234", out.getvalue())
        self.assertIn("1-250000 Hz", out.getvalue())
        self.assertIn("freq preset", out.getvalue())
        self.assertIn("heartbeat off", out.getvalue())
        self.assertIn("heartbeat on", out.getvalue())
        self.assertIn("drift 0.25", out.getvalue())
        self.assertIn("drift preset", out.getvalue())
        for field, choices in VALUES.items():
            self.assertIn([field, *choices], [line.split() for line in out.getvalue().splitlines()])

    def test_require_ack_and_valid_readback(self):
        saved = self.shell(None, SHOW)
        for responses in [[saved, "Update failed", saved],
                          [saved, "Saved shape sine", saved],
                          [saved, "Saved shape sine", "shape sine"]]:
            with self.subTest(responses=responses), self.assertRaises((RuntimeError, ValueError)):
                self.send.side_effect = responses
                self.cli("shape", "sine")

    def test_show_and_passthrough(self):
        self.assertEqual(self.cli("show"), self.cli("trainer", "settings", "show"))
        self.assertEqual(self.cli("kernel", "uptime"), "Uptime: 123 ms")
        self.assertEqual(self.lines, [SHOW, SHOW, "kernel uptime"])

    def test_interactive_invalid_then_set_and_read(self):
        with patch("builtins.input", side_effect=["freq bad", "freq 1khz", "freq", "exit"]):
            output = self.cli()
        self.open.assert_called_once()
        self.assertIn("Saved freq 1kHz", output)
        self.assertEqual(output.splitlines()[-1], "freq 1kHz")
        self.assertEqual(self.lines, [SHOW, "trainer settings set freq 1kHz", SHOW, SHOW])
