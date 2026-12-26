import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import command_tester_model as model


DB = (
    Path(__file__).resolve().parents[2]
    / "mcu-command-database" / "sanbot_mcu_commands.sqlite"
)


class CatalogueTests(unittest.TestCase):
    def test_all_ids_and_receive_metadata(self):
        commands = model.load_catalogue(DB)
        self.assertEqual([command.id for command in commands], list(range(1, 85)))
        self.assertEqual(len({command.name for command in commands}), 84)
        battery = commands[45]
        self.assertEqual(battery.name, "QueryBatteryCommand")
        self.assertEqual(battery.ack, "0x01")
        self.assertTrue(any("battery" in line.lower() for line in battery.response[1:]))
        self.assertIn("battery reading", battery.observation)
        self.assertTrue(commands[0].response[0].startswith("Unknown:"))

    def test_missing_database_is_not_created(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "missing.sqlite"
            with self.assertRaises(ValueError):
                model.load_catalogue(path)
            self.assertFalse(path.exists())


class ProgressTests(unittest.TestCase):
    def test_round_trip_and_update(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "progress.json"
            progress = model.Progress(path)
            self.assertEqual(progress.entries, {})
            self.assertIsNone(progress.cursor)
            for index, status in enumerate(("success", "failure", "skip", "untested"), 1):
                progress.entries[str(index)] = {"status": status, "note": "Note\nLine 2"}
            progress.cursor = 4
            progress.save()
            loaded = model.Progress(path)
            self.assertEqual(loaded.entries, progress.entries)
            self.assertEqual(loaded.cursor, 4)
            loaded.entries["2"] = {"status": "success", "note": "Retest"}
            loaded.cursor = None
            loaded.save()
            self.assertEqual(model.Progress(path).entries, loaded.entries)
            self.assertIsNone(model.Progress(path).cursor)

    def test_corruption_is_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "progress.json"
            for invalid in (
                "{", "[]", '{"entries": {}, "cursor": true}',
                '{"entries": {}, "cursor": null, "cursor": 2}',
                '{"entries": {"1": {"note": "", "status": "other"}}, "cursor": null}',
            ):
                with self.subTest(invalid=invalid):
                    path.write_text(invalid, encoding="utf-8")
                    with self.assertRaises(ValueError):
                        model.Progress(path)
                    self.assertEqual(path.read_text(encoding="utf-8"), invalid)

    def test_replace_failure_preserves_original_and_removes_temp_file(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "progress.json"
            progress = model.Progress(path)
            progress.save()
            progress.cursor = 4
            with patch.object(model.os, "replace", side_effect=OSError("replace failed")):
                with self.assertRaisesRegex(OSError, "replace failed"):
                    progress.save()
            self.assertIsNone(model.Progress(path).cursor)
            self.assertEqual(list(path.parent.iterdir()), [path])


class CliTests(unittest.TestCase):
    @patch.object(model.subprocess, "run")
    def test_preview_always_uses_test_debug_and_literal_arguments(self, run):
        run.return_value = subprocess.CompletedProcess([], 0, "preview\n")
        command = model.load_catalogue(DB)[0]
        args = ["x=a; b", "--target", "bottom"]
        self.assertEqual(model.run_preview("smb", DB, command, args), "preview\n")
        self.assertEqual(run.call_args.args[0], [
            "smb", "--db", str(DB), "--test", "--debug", "send-command",
            command.name, *args,
        ])
        self.assertFalse(run.call_args.kwargs["shell"])
        self.assertGreater(run.call_args.kwargs["timeout"], 0)

    @patch.object(model.subprocess, "run")
    def test_usb_only_uses_take_control(self, run):
        run.return_value = subprocess.CompletedProcess([], 0, "claim check\n")
        self.assertEqual(model.grab_usb("smb", True), "claim check\n")
        self.assertEqual(run.call_args.args[0], ["smb", "--test", "take-control"])
        self.assertEqual(model.grab_usb("smb", False), "claim check\n")
        self.assertEqual(run.call_args.args[0], ["smb", "take-control"])
        with self.assertRaises(ValueError):
            model.grab_usb("smb", None)
        self.assertEqual(run.call_count, 2)

    @patch.object(model.subprocess, "run")
    def test_timeout_and_nonzero_exit_surface_errors(self, run):
        run.side_effect = subprocess.TimeoutExpired("smb", 10)
        with self.assertRaisesRegex(OSError, "timed out"):
            model.grab_usb("smb", True)
        run.side_effect = None
        run.return_value = subprocess.CompletedProcess([], 1, "unknown option\n")
        with self.assertRaisesRegex(OSError, "unknown option"):
            model.run_preview("smb", DB, "QueryBatteryCommand", [])


if __name__ == "__main__":
    unittest.main()
