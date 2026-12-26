"""Catalogue, local progress, and CLI adapters for Command Tester."""

import json
import os
import sqlite3
import subprocess
import tempfile
from collections import defaultdict
from contextlib import closing
from dataclasses import dataclass
from pathlib import Path
from typing import List, Optional


OBSERVATIONS = {
    "WhiteLightCommand": "Observe whether the white light changes to the requested state.",
    "LEDLightCommand": "Observe the requested LED target, color and pattern.",
    "LiliNormalExpression": "Observe whether the face switches to the requested expression.",
    "ProjectorCommand": "Observe whether the projector powers on or off as requested.",
    "QueryProjectorSwitch": "Compare reported switch status with the projector's state.",
    "QueryBatteryCommand": "Compare the reported battery reading with the robot's display.",
}


@dataclass(frozen=True)
class Command:
    id: int
    name: str
    group: str
    description: str
    template: str
    ack: Optional[str]
    response: List[str]
    observation: str


def load_catalogue(path):
    """Read commands in stable ID order without modifying the database."""
    uri = Path(path).resolve().as_uri() + "?mode=ro"
    try:
        with closing(sqlite3.connect(uri, uri=True)) as db:
            rows = db.execute("""
                SELECT command_id, canonical_name, command_group, description,
                       payload_template, ack_default_hex, class_name
                FROM commands ORDER BY command_id
            """).fetchall()
            fields = defaultdict(list)
            for case_id, name, expression in db.execute("""
                SELECT receive_case_id, field_name, decode_expr
                FROM receive_payload_fields ORDER BY receive_field_id
            """):
                fields[case_id].append(f"  {name}: {expression}")
            formats = defaultdict(list)
            for case_id, name, match, content in db.execute("""
                SELECT receive_case_id, decoded_class_name, payload_match_expr,
                       decoded_content
                FROM mcu_receive_cases ORDER BY receive_case_id
            """):
                formats[name].append(
                    f"Catalogued receive match: {match or 'unknown'}; {content}"
                )
                formats[name].extend(fields[case_id])
    except sqlite3.Error as exc:
        raise ValueError(f"Cannot read command catalogue {path}: {exc}") from exc
    return [
        Command(
            id_, name, group, description, template, ack,
            list(formats[class_name]) if class_name in formats else
            ["Unknown: no matching receive format in the catalogue."],
            OBSERVATIONS.get(name, "Unknown; record what you observe."),
        )
        for id_, name, group, description, template, ack, class_name in rows
    ]


def _unique_keys(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError(f"Duplicate JSON key: {key}")
        result[key] = value
    return result


class Progress:
    """Local progress keyed by catalogue ID, with atomic replacement."""

    def __init__(self, path, catalogue=None):
        self.path = Path(path)
        self.catalogue = catalogue
        self.entries = {}
        self.cursor = None
        try:
            with self.path.open(encoding="utf-8") as source:
                data = json.load(source, object_pairs_hook=_unique_keys)
        except FileNotFoundError:
            return
        except ValueError as exc:
            raise ValueError(f"Invalid progress file {self.path}: {exc}") from exc
        if not isinstance(data, dict) or data.pop("catalogue", None) != catalogue:
            raise ValueError("Progress belongs to another database revision. Use --progress PATH.")
        self._validate(data)
        self.entries = data["entries"]
        self.cursor = data["cursor"]

    @staticmethod
    def _validate(data):
        if not isinstance(data, dict) or set(data) != {"entries", "cursor"}:
            raise ValueError("Progress must contain entries and cursor")
        cursor = data["cursor"]
        if cursor is not None and (type(cursor) is not int or cursor < 1):
            raise ValueError("Progress cursor must be a positive command ID or null")
        entries = data["entries"]
        if not isinstance(entries, dict):
            raise ValueError("Progress entries must be an object")
        for key, entry in entries.items():
            if (not isinstance(key, str) or not key.isascii() or
                    not key.isdecimal() or key.startswith("0")):
                raise ValueError(f"Invalid progress command ID: {key!r}")
            if (not isinstance(entry, dict) or set(entry) != {"status", "note"}
                    or entry["status"] not in ("success", "failure", "skip", "untested")
                    or not isinstance(entry["note"], str)):
                raise ValueError(f"Invalid progress entry for command {key}")

    def save(self):
        data = {"entries": self.entries, "cursor": self.cursor}
        self._validate(data)
        if self.catalogue is not None:
            data["catalogue"] = self.catalogue
        temporary = None
        try:
            with tempfile.NamedTemporaryFile(
                mode="w", encoding="utf-8", dir=self.path.parent,
                prefix=f".{self.path.name}.", delete=False,
            ) as target:
                temporary = target.name
                json.dump(data, target, indent=2)
                target.write("\n")
                target.flush()
                os.fsync(target.fileno())
            os.replace(temporary, self.path)
            temporary = None
        finally:
            if temporary is not None:
                os.unlink(temporary)


def _run(argv):
    try:
        result = subprocess.run(
            argv, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
            stdin=subprocess.DEVNULL, text=True, errors="replace",
            timeout=10, shell=False,
        )
    except subprocess.TimeoutExpired as exc:
        raise OSError(f"smb timed out after {exc.timeout} seconds") from exc
    if result.returncode != 0:
        raise OSError(f"smb exited {result.returncode}: {result.stdout.strip()}")
    return result.stdout


def run_preview(smb, db, command, args):
    """Build packet output without sending it. Accept a Command or its name."""
    name = command.name if isinstance(command, Command) else command
    return _run([
        os.fspath(smb), "--db", os.fspath(db), "--test", "--debug",
        "send-command", name, *args,
    ])


def grab_usb(smb, dry_run):
    """Run only the USB claim check. A live claim ends when smb exits."""
    if type(dry_run) is not bool:
        raise ValueError("dry_run must be a bool")
    flags = ["--test"] if dry_run else []
    return _run([os.fspath(smb), *flags, "take-control"])
