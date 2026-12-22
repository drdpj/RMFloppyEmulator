#!/usr/bin/env python3
# RMFloppyEmulator - a Raspberry Pi Pico 2 replacement for the RML 480Z's disk unit
# Copyright (C) 2026 Daniel Jameson
#
# This program is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation, either version 3 of the License, or
# (at your option) any later version.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this program.  If not, see <https://www.gnu.org/licenses/>.
"""Joins the lines of wrapped Markdown, a line a paragraph or list item, for a GitHub release: its page shows every
line break in the notes as one. The notes in release-notes/ stay wrapped; .github/workflows/release.yml runs this.

usage: join_lines.py NOTES.md > JOINED.md

Code blocks, tables, headings, quotes and lines that end in a hard break (two spaces or a backslash) stay as they are.
"""
import re
import sys

STARTS = re.compile(r"\s*([-*+] |\d+[.)] |#{1,6} |\||>|<|```|~~~)")  # a line that starts something of its own
ENDS = re.compile(r"\s*(#{1,6} |\||>|<|```|~~~)|.*(  |\\)$|\s*$")  # a line nothing is joined to


def join(text):
    out, fenced = [], False
    for line in text.splitlines():
        fence = re.match(r"\s*(```|~~~)", line)
        alone = fenced or fence or not line.strip() or STARTS.match(line) or not out or ENDS.match(out[-1])
        if alone:
            out.append(line)
        else:
            out[-1] += " " + line.strip()
        if fence:
            fenced = not fenced
    return "\n".join(out) + "\n"


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    with open(sys.argv[1], encoding="utf-8") as f:
        sys.stdout.write(join(f.read()))
