#!/usr/bin/env python3
"""Terminal checklist and packet preview for the Sanbot MCU catalogue."""

import argparse
from collections import Counter
import curses
import fcntl
import hashlib
import os
from pathlib import Path
import shlex
import sqlite3
import sys
from textwrap import wrap

from command_tester_model import Progress, grab_usb, load_catalogue, run_preview


CORE = Path(__file__).resolve().parents[1]
MARKS = {"success": "+", "failure": "-", "skip": "~", "untested": "."}
HELP = [
    "Arrows select a command. Enter opens its details. j jumps to a number.",
    "Use the same result keys to redo a completed item. Results advance one item.",
    "s/f/k record success, failure or skip. S/F/K also ask for a comment.",
    "n edits the selected item's comment. p previews the selected packet.",
    ": opens the custom command preview prompt. u requests a USB claim check.",
    "Live commands are supervised separately. Preview and ACK do not prove success.",
    "q quits. Esc closes a detail view or cancels an input.",
]


class Tester:
    def __init__(self, screen, commands, progress, options):
        self.screen = screen
        self.commands = commands
        self.progress = progress
        self.options = options
        self.index = next(
            (i for i, c in enumerate(commands) if c.id == progress.cursor),
            next((i for i, c in enumerate(commands)
                  if self.entry(c).get("status", "untested") == "untested"), 0),
        )
        self.detail = False
        self.detail_offset = 0
        self.message = ""
        self.columns = self.rows = 1
        self.colors = {}
        if curses.has_colors():
            curses.start_color()
            background = curses.COLOR_BLACK
            try:
                curses.use_default_colors()
                background = -1
            except curses.error:
                pass
            for number, (status, color) in enumerate(zip(MARKS, (
                curses.COLOR_GREEN, curses.COLOR_RED, curses.COLOR_YELLOW,
                curses.COLOR_WHITE,
            )), 1):
                curses.init_pair(number, color, background)
                self.colors[status] = curses.color_pair(number)

    @property
    def command(self):
        return self.commands[self.index]

    def entry(self, command):
        return self.progress.entries.get(str(command.id), {})

    def write(self, y, x, message, attrs=0):
        height, width = self.screen.getmaxyx()
        if not (0 <= y < height and 0 <= x < width - 1):
            return
        # Escape controls in catalogue, comments and subprocess output.
        message = "".join(c if c.isprintable() else " " for c in str(message))
        try:
            self.screen.addnstr(y, x, message, width - x - 1, attrs)
        except curses.error:
            pass

    def lines(self, paragraphs):
        width = max(1, self.screen.getmaxyx()[1] - 2)
        return [line for paragraph in paragraphs for piece in str(paragraph).split("\n")
                for line in (wrap(piece, width) or [""])]

    def header(self):
        self.screen.erase()
        self.write(0, 0, "Command Tester", curses.A_BOLD)
        self.write(1, 0, "Enter ? for help")

    def details(self):
        c = self.command
        return [
            f"{self.index + 1}. {c.name} | {c.group}",
            c.description,
            "Preview: " + shlex.join([
                str(self.options.smb), "--db", str(self.options.db), "--test",
                "--debug", "send-command", c.name,
            ]) + " [key=value ...]",
            f"Expected packet fields: {c.template or 'Unknown'}",
            f"Default ACK flag: {c.ack or 'Unknown'}",
            "Catalogue receive decoder (delivery is unverified):",
            *(c.response or ["Unknown"]),
            f"Physical observation: {c.observation or 'Unknown; record what you observe.'}",
            "A packet preview or ACK does not verify device behavior.",
            f"Result: {self.entry(c).get('status', 'untested')}",
            f"Comment: {self.entry(c).get('note') or '(none)'}",
        ]

    def draw(self):
        self.header()
        height, width = self.screen.getmaxyx()
        counts = Counter(self.entry(c).get("status", "untested") for c in self.commands)
        total = len(self.commands)
        self.write(2, 0, f"{total - counts['untested']}/{total} recorded  "
                   f"+{counts['success']}  -{counts['failure']}  ~{counts['skip']}")
        if height < 10 or width < 26:
            self.write(4, 0, "Resize terminal to continue.")
        elif self.detail:
            self.write(height - 4, 0, f"{self.index + 1}. {self.command.name}")
            lines = self.lines(self.details())
            visible = height - 7
            self.detail_offset = min(self.detail_offset, max(0, len(lines) - visible))
            for y, line in enumerate(lines[self.detail_offset:self.detail_offset + visible], 3):
                self.write(y, 0, line)
        else:
            cell = max(6, len(str(total)) + 3)
            self.columns = max(1, (width - 1) // cell)
            self.rows = max(1, min(height - 9, (total + self.columns - 1) // self.columns))
            first = (self.index // (self.rows * self.columns)) * self.rows * self.columns
            for i in range(first, min(total, first + self.rows * self.columns)):
                row, col = divmod(i - first, self.columns)
                status = self.entry(self.commands[i]).get("status", "untested")
                attrs = self.colors.get(status, 0)
                if i == self.index:
                    attrs |= curses.A_REVERSE
                self.write(4 + row, col * cell, f"{i + 1:>{cell - 3}}{MARKS[status]} ", attrs)
            self.write(height - 5, 0, f"{self.index + 1}. {self.command.name}")
            note = self.entry(self.command).get("note")
            if note:
                self.write(height - 4, 0, f"Comment: {note}")
        if height >= 4:
            self.write(height - 3, 0, "Success   Failure   Skip")
            for x in (0, 10, 21):
                if x < width - 1:
                    try:
                        self.screen.chgat(height - 3, x, 1, curses.A_UNDERLINE)
                    except curses.error:
                        pass
            self.write(height - 2, 0, self.message)
        self.screen.refresh()

    def page(self, title, paragraphs):
        offset = 0
        while True:
            self.header()
            height, _ = self.screen.getmaxyx()
            lines = self.lines(paragraphs)
            size = max(1, height - 5)
            offset = min(max(0, offset), max(0, len(lines) - size))
            self.write(2, 0, title, curses.A_BOLD)
            for row, line in enumerate(lines[offset:offset + size], 3):
                self.write(row, 0, line)
            self.write(height - 1, 0, "Arrows / PgUp / PgDn   Esc to close")
            self.screen.refresh()
            key = self.screen.get_wch()
            if key in ("\x1b", "\n", "\r", "q", curses.KEY_ENTER):
                return
            offset += {curses.KEY_UP: -1, curses.KEY_DOWN: 1,
                       curses.KEY_PPAGE: -size, curses.KEY_NPAGE: size}.get(key, 0)

    def prompt(self, label, help_text, initial=""):
        value = initial
        position = len(value)
        while True:
            self.header()
            height, width = self.screen.getmaxyx()
            self.write(3, 0, label, curses.A_BOLD)
            self.write(4, 0, "? for field help   Enter to submit   Esc to cancel")
            start = max(0, position - max(1, width - 3))
            self.write(6, 0, value[start:])
            if height > 6 and width > 1:
                self.screen.move(6, min(position - start, width - 2))
            self.screen.refresh()
            key = self.screen.get_wch()
            if key == "\x1b":
                return None
            if key in ("\n", "\r", curses.KEY_ENTER):
                if value != "?":
                    return value
                value, position = initial, len(initial)
                self.page(label, [help_text])
            elif key == "?":
                self.page(label, [help_text])
            elif key == "\x16":
                literal = self.screen.get_wch()
                if isinstance(literal, str) and literal.isprintable() and len(value) < 4096:
                    value = value[:position] + literal + value[position:]
                    position += 1
            elif key in (curses.KEY_BACKSPACE, "\b", "\x7f") and position:
                value = value[:position - 1] + value[position:]
                position -= 1
            elif key == curses.KEY_DC:
                value = value[:position] + value[position + 1:]
            elif key in (curses.KEY_LEFT, curses.KEY_RIGHT):
                position = min(len(value), max(0, position + (1 if key == curses.KEY_RIGHT else -1)))
            elif key == curses.KEY_HOME:
                position = 0
            elif key == curses.KEY_END:
                position = len(value)
            elif key == "\x15":
                value, position = "", 0
            elif isinstance(key, str) and key.isprintable() and len(value) < 4096:
                value = value[:position] + key + value[position:]
                position += 1

    def persist(self, index, entry=None):
        previous = self.progress.cursor
        key = str(self.command.id)
        previous_entry = self.progress.entries.get(key)
        self.progress.cursor = self.commands[index].id
        if entry is not None:
            self.progress.entries[key] = entry
        try:
            self.progress.save()
        except OSError:
            self.progress.cursor = previous
            if previous_entry is None:
                self.progress.entries.pop(key, None)
            else:
                self.progress.entries[key] = previous_entry
            raise
        self.index = index
        self.detail_offset = 0

    def result(self, key):
        status = {"s": "success", "f": "failure", "k": "skip"}[key.lower()]
        note = self.entry(self.command).get("note", "")
        if key.isupper():
            note = self.comment()
            if note is None:
                return
        self.persist((self.index + 1) % len(self.commands), {"status": status, "note": note})
        self.message = f"Recorded {status}."

    def comment(self):
        return self.prompt("Comment", "Record what you observed. Ctrl-U clears the field.",
                           self.entry(self.command).get("note", ""))

    def preview(self, custom=False):
        if custom:
            prompt = self.prompt("Custom command :3", "Enter a catalogue name followed by "
                                 "key=value arguments. Only packet preview is available.")
        else:
            prompt = self.prompt(f"Arguments for {self.command.name}",
                                 f"Use key=value pairs, or Enter for no arguments.\n"
                                 f"Expected fields: {self.command.template or 'Unknown'}")
        if prompt is None:
            return
        args = shlex.split(prompt)
        name = self.command.name
        if custom:
            if not args:
                return
            name = args.pop(0)
            match = next((c for c in self.commands if c.name.casefold() == name.casefold()), None)
            if match is None:
                raise ValueError("Enter an exact catalogue command name.")
            name = match.name
        if any("=" not in arg or arg.startswith("=") for arg in args):
            raise ValueError("Arguments must use key=value.")
        result = run_preview(self.options.smb, self.options.db, name, args)
        self.page("Packet preview", [shlex.join([name, *args]), result])

    def run(self):
        while True:
            self.draw()
            key = self.screen.get_wch()
            self.message = ""
            try:
                if key == "q":
                    return
                if key == "?":
                    self.page("Help", HELP)
                elif any(size < minimum for size, minimum in
                         zip(self.screen.getmaxyx(), (10, 26))):
                    continue
                elif key in ("\n", "\r", curses.KEY_ENTER, "\x1b"):
                    self.detail = key != "\x1b" and not self.detail
                    self.detail_offset = 0
                elif key in ("s", "f", "k", "S", "F", "K"):
                    self.result(key)
                elif key == "n":
                    note = self.comment()
                    if note is not None:
                        self.persist(self.index, {
                            "status": self.entry(self.command).get("status", "untested"),
                            "note": note,
                        })
                elif key == "j":
                    number = self.prompt("Jump to command number",
                                         f"Enter a number from 1 to {len(self.commands)}.")
                    if number is not None:
                        index = int(number) - 1
                        if not 0 <= index < len(self.commands):
                            raise ValueError("Command number out of range.")
                        self.persist(index)
                elif key in ("p", ":"):
                    self.preview(custom=key == ":")
                elif key == "u":
                    if not self.options.no_usb:
                        self.page("USB re-grab", [
                            "A busy device may be reset or have its kernel driver detached.",
                            "Success means at least one endpoint was claimed.",
                            "The claim is released when smb exits.",
                        ])
                    answer = self.prompt(
                        "USB re-grab (type yes to confirm)",
                        "Runs smb take-control. A busy device may be reset or have its "
                        "kernel driver detached. Success means at least one endpoint was "
                        "claimed. Any claim is released on exit. --no-usb previews this.",
                    )
                    if answer == "yes":
                        self.page("USB claim", [
                            grab_usb(self.options.smb, self.options.no_usb),
                            "A successful live check can mean only one endpoint was claimed.",
                            "Any claim was released when smb exited.",
                        ])
                elif self.detail and key in (curses.KEY_UP, curses.KEY_DOWN,
                                              curses.KEY_PPAGE, curses.KEY_NPAGE):
                    step = max(1, self.screen.getmaxyx()[0] - 7)
                    self.detail_offset = max(0, self.detail_offset + {
                        curses.KEY_UP: -1, curses.KEY_DOWN: 1, curses.KEY_PPAGE: -step,
                        curses.KEY_NPAGE: step,
                    }[key])
                elif key in (curses.KEY_UP, curses.KEY_DOWN, curses.KEY_LEFT, curses.KEY_RIGHT,
                             curses.KEY_PPAGE, curses.KEY_NPAGE, curses.KEY_HOME, curses.KEY_END):
                    step = self.columns * self.rows
                    index = self.index + {
                        curses.KEY_UP: -self.columns, curses.KEY_DOWN: self.columns,
                        curses.KEY_LEFT: -1, curses.KEY_RIGHT: 1,
                        curses.KEY_PPAGE: -step, curses.KEY_NPAGE: step,
                        curses.KEY_HOME: -self.index, curses.KEY_END: len(self.commands),
                    }[key]
                    self.persist(min(len(self.commands) - 1, max(0, index)))
            except (ValueError, OSError) as error:
                self.page("Error", [str(error)])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--db", type=Path, default=Path(os.environ.get(
        "SANBOT_MCU_COMMAND_DB") or CORE.parent / "mcu-command-database/sanbot_mcu_commands.sqlite"))
    parser.add_argument("--smb", type=Path, default=CORE / "smb")
    parser.add_argument("--progress", type=Path, default=CORE / ".command-tester-progress.json")
    parser.add_argument("--no-usb", action="store_true", help="Preview explicit USB claim checks")
    options = parser.parse_args()
    options.smb = options.smb.resolve()
    options.db = options.db.resolve()
    try:
        commands = load_catalogue(options.db)
        if not commands:
            raise ValueError("The command database is empty.")
        options.progress = options.progress.resolve()
        options.progress.parent.mkdir(parents=True, exist_ok=True)
        with options.progress.with_suffix(options.progress.suffix + ".lock").open("a") as lock:
            try:
                fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
            except BlockingIOError as error:
                raise ValueError("Another Command Tester is using this progress file.") from error
            digest = hashlib.sha256(options.db.read_bytes()).hexdigest()
            progress = Progress(options.progress, catalogue=digest)
            curses.wrapper(lambda screen: Tester(screen, commands, progress, options).run())
    except KeyboardInterrupt:
        return 130
    except (OSError, ValueError, sqlite3.Error, curses.error) as error:
        print(f"Command Tester: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
