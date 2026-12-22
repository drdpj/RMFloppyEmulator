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
"""Build the user manual, one indexed PDF made from the project's Markdown documents.

usage: build.py OUT.pdf [--ref REF] [--keep DIR]

Needs pandoc (3.1.2 or later) and typst on the PATH. Each document is read by pandoc as GitHub Markdown, its
headings are pushed down a level under the manual's parts and given ids unique to the manual, and its links are
pointed into the PDF where the target is in it, or at GitHub (REF: a branch, tag or commit; default main) where
it isn't. A link into the manual that doesn't land on a heading is an error, so the PDF has no dead links.
"""
import argparse
import json
import os
import posixpath
import re
import shutil
import subprocess
import sys
import tempfile
from datetime import date
from html import unescape
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
HERE = Path(__file__).resolve().parent
GITHUB = "https://github.com/drdpj/RMFloppyEmulator"

# (part title, [(document, the section of it to leave out, if any)])
PARTS = [
    ("Using it", [
        ("README.md", "Documentation"),  # the manual's contents replace the README's list of documents
        ("docs/quickstart.md", None),
        ("docs/sd-card.md", None),
        ("docs/hardware.md", None),
        ("docs/firmware.md", None),
        ("tools/comms/README.md", None),
        ("tools/auxprint/README.md", None),
    ]),
    ("How it works", [
        ("docs/how-it-works.md", None),
        ("docs/protocol.md", None),
    ]),
    ("Appendix", [
        ("THIRD-PARTY-NOTICES.md", None),
    ]),
]
DOCS = [d for _, docs in PARTS for d, _ in docs]


def slug(doc):
    return "doc-" + re.sub(r"[^a-z0-9]+", "-", doc.lower().removesuffix(".md")).strip("-")


def version():
    text = (ROOT / "src/core/version.h").read_text()
    return re.search(r'#define RMFE_VERSION\s+"([^"]+)"', text).group(1)


def pandoc_json(path):
    out = subprocess.run(["pandoc", "-f", "gfm", "-t", "json", str(path)], check=True, capture_output=True,
                         text=True).stdout
    return json.loads(out)


def text_of(inlines):
    parts = []
    for i in inlines:
        t = i["t"]
        if t == "Str":
            parts.append(i["c"])
        elif t in ("Space", "SoftBreak", "LineBreak"):
            parts.append(" ")
        elif t == "Code":
            parts.append(i["c"][1])
        elif t in ("Emph", "Strong", "Strikeout", "Underline", "SmallCaps", "Superscript", "Subscript"):
            parts.append(text_of(i["c"]))
        elif t in ("Link", "Span"):
            parts.append(text_of(i["c"][1]))
        elif t == "Quoted":
            parts.append(text_of(i["c"][1]))
    return "".join(parts)


class Doc:
    """One document's AST, rewritten for the manual."""

    def __init__(self, doc, leave_out, ref, problems):
        self.doc, self.ref, self.problems = doc, ref, problems
        self.dir = posixpath.dirname(doc)
        ast = pandoc_json(ROOT / doc)
        self.blocks = self.drop_section(ast["blocks"], leave_out) if leave_out else ast["blocks"]
        self.ids = set()
        self.links = []  # (target id, link text), checked once every document is in
        self.first = True

    def drop_section(self, blocks, title):
        out, skipping, level = [], False, 0
        for b in blocks:
            if b["t"] == "Header":
                if skipping and b["c"][0] <= level:
                    skipping = False
                if text_of(b["c"][2]) == title:
                    skipping, level = True, b["c"][0]
            if not skipping:
                out.append(b)
        if len(out) == len(blocks):
            self.problems.append(f"{self.doc}: no section {title!r} to leave out")
        return out

    def github(self, path, frag):
        kind = "tree" if (ROOT / path).is_dir() else "blob"
        if not (ROOT / path).exists():
            self.problems.append(f"{self.doc}: link to {path}, which doesn't exist")
        return f"{GITHUB}/{kind}/{self.ref}/{path}" + (f"#{frag}" if frag else "")

    def target(self, url, text):
        """A link's new target: an id in the manual (#...), or a URL."""
        if re.match(r"^[a-z][a-z0-9+.-]*:", url):
            return url
        path, _, frag = url.partition("#")
        if not path:
            dest = self.doc
        else:
            dest = posixpath.normpath(posixpath.join(self.dir, path))
            if (ROOT / dest).is_dir() and (ROOT / dest / "README.md").exists() and \
                    posixpath.join(dest, "README.md") in DOCS:
                dest = posixpath.join(dest, "README.md")
        if dest not in DOCS:
            return self.github(dest, frag)
        ident = f"{slug(dest)}--{frag}" if frag else slug(dest)
        self.links.append((ident, text))
        return "#" + ident

    def image(self, src):
        if re.match(r"^[a-z]+:", src):
            return None  # a badge or other remote image: not in a PDF
        path = ROOT / posixpath.normpath(posixpath.join(self.dir, src))
        if not path.exists():
            self.problems.append(f"{self.doc}: image {src} doesn't exist")
        return str(path)

    def html_image(self, html):
        """<p align="center"><img src=... alt=... width=...></p>, as the documents write a centred picture, or several
        side by side."""
        m = re.fullmatch(r'\s*(?:<p[^>]*>)?((?:\s*<img\s[^>]*>)+)\s*(?:</p>)?\s*', html, re.S)
        if not m:
            return None
        images = []
        for tag in re.findall(r'<img\s([^>]*)>', m.group(1)):
            attrs = dict(re.findall(r'(\w+)="([^"]*)"', tag))
            src = self.image(attrs.get("src", ""))
            if not src:
                return None
            width = attrs.get("width")
            kv = [["width", f"{min(100, int(width) * 100 // 900)}%"]] if width else []
            alt = [{"t": "Str", "c": unescape(attrs.get("alt", ""))}]
            images += [{"t": "Space"}] if images else []
            images.append({"t": "Image", "c": [["", [], kv], alt, [src, ""]]})
        return {"t": "Figure", "c": [["", [], []], [None, []], [{"t": "Plain", "c": images}]]}

    def inlines(self, xs):
        out = []
        for i in xs:
            t = i["t"]
            if t == "Link":
                attr, content, (url, title) = i["c"]
                content = self.inlines(content)
                if not content:  # only a badge's image
                    continue
                i = {"t": "Link", "c": [attr, content, [self.target(url, text_of(content)), title]]}
            elif t == "Image":
                attr, alt, (src, title) = i["c"]
                src = self.image(src)
                if not src:
                    continue
                i = {"t": "Image", "c": [attr, alt, [src, title]]}
            elif t == "RawInline":
                fmt, html = i["c"]
                if fmt == "html" and re.fullmatch(r"<br\s*/?>", html.strip()):
                    i = {"t": "LineBreak"}
                else:
                    self.problems.append(f"{self.doc}: raw inline {html!r} dropped")
                    continue
            elif t in ("Emph", "Strong", "Strikeout", "Underline", "SmallCaps", "Superscript", "Subscript"):
                i = {"t": t, "c": self.inlines(i["c"])}
            elif t in ("Span",):
                i = {"t": t, "c": [i["c"][0], self.inlines(i["c"][1])]}
            elif t == "Quoted":
                i = {"t": t, "c": [i["c"][0], self.inlines(i["c"][1])]}
            elif t == "Note":
                i = {"t": t, "c": self.blocklist(i["c"])}
            out.append(i)
        # drop the spaces and breaks left between removed badges
        while out and out[0]["t"] in ("Space", "SoftBreak"):
            out.pop(0)
        return out

    def blocklist(self, bs):
        out = []
        for b in bs:
            b = self.block(b)
            if b is not None:
                out.append(b)
        return out

    def block(self, b):
        t = b["t"]
        c = b.get("c")
        if t == "Header":
            level, (ident, classes, kv), content = c
            ident = slug(self.doc) if self.first else f"{slug(self.doc)}--{ident}"
            self.first = False
            self.ids.add(ident)
            return {"t": "Header", "c": [level + 1, [ident, classes, kv], self.inlines(content)]}
        if t in ("Para", "Plain"):
            xs = self.inlines(c)
            return {"t": t, "c": xs} if xs else None
        if t == "RawBlock":
            fmt, html = c
            img = self.html_image(html) if fmt == "html" else None
            if img is None:
                self.problems.append(f"{self.doc}: raw block {html[:60]!r} dropped")
            return img
        if t == "BlockQuote":
            return {"t": t, "c": self.blocklist(c)}
        if t in ("BulletList",):
            return {"t": t, "c": [self.blocklist(item) for item in c]}
        if t == "OrderedList":
            return {"t": t, "c": [c[0], [self.blocklist(item) for item in c[1]]]}
        if t == "DefinitionList":
            return {"t": t, "c": [[self.inlines(term), [self.blocklist(d) for d in defs]] for term, defs in c]}
        if t == "Div":
            return {"t": t, "c": [c[0], self.blocklist(c[1])]}
        if t == "Table":
            attr, caption, colspecs, head, bodies, foot = c

            def rows(rs):
                return [[ra, [[ca, al, rs_, cs, self.blocklist(cb)] for ca, al, rs_, cs, cb in cells]]
                        for ra, cells in rs]
            head = [head[0], rows(head[1])]
            bodies = [[ba, rhc, rows(hr), rows(br)] for ba, rhc, hr, br in bodies]
            foot = [foot[0], rows(foot[1])]
            return {"t": t, "c": [attr, caption, colspecs, head, bodies, foot]}
        return b  # CodeBlock, HorizontalRule, LineBlock: as they are


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("out")
    ap.add_argument("--ref", default="main", help="the GitHub ref for links to files outside the manual")
    ap.add_argument("--keep", help="also write the intermediate .typ here, for looking at")
    args = ap.parse_args()

    problems = []
    blocks, all_ids, all_links = [], set(), []
    for n, (part, docs) in enumerate(PARTS, 1):
        part_id = f"part-{n}"
        blocks.append({"t": "Header", "c": [1, [part_id, [], []], [{"t": "Str", "c": part}]]})
        for doc, leave_out in docs:
            d = Doc(doc, leave_out, args.ref, problems)
            body = d.blocklist(d.blocks)
            blocks += body
            all_ids |= d.ids
            all_links += [(doc, i, txt) for i, txt in d.links]
    for doc, ident, txt in all_links:
        if ident not in all_ids:
            problems.append(f"{doc}: link {txt!r} goes to #{ident}, which isn't a heading in the manual")
    for p in problems:
        print(f"build.py: {p}", file=sys.stderr)
    if problems:
        return 1

    ver = version()
    ast = {"pandoc-api-version": pandoc_json(ROOT / "docs/status.md")["pandoc-api-version"], "meta": {},
           "blocks": blocks}
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        (tmp / "manual.json").write_text(json.dumps(ast))
        typ = tmp / "manual.typ"
        subprocess.run(["pandoc", "-f", "json", "-t", "typst", "--template", str(HERE / "template.typ"),
                        "-V", f"version={ver}", "-V", f"date={date.today().isoformat()}",
                        "-V", f"ref={args.ref}", "-o", str(typ), str(tmp / "manual.json")], check=True)
        if args.keep:
            shutil.copy(typ, args.keep)
        subprocess.run(["typst", "compile", "--ignore-system-fonts", "--root", "/", str(typ), os.path.abspath(args.out)], check=True)
    print(f"build.py: {args.out}: RMFloppyEmulator {ver} manual")
    return 0


if __name__ == "__main__":
    sys.exit(main())
