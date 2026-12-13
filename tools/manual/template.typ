// RMFloppyEmulator - a Raspberry Pi Pico 2 replacement for the RML 480Z's disk unit
// Copyright (C) 2026 Daniel Jameson
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program.  If not, see <https://www.gnu.org/licenses/>.

// The manual's layout, a pandoc template for its typst writer (tools/manual/build.py fills it in).
// Heading levels: 1 is a part, 2 a document, 3 and below the document's own sections.

#let horizontalrule = line(start: (25%, 0%), end: (75%, 0%), stroke: 0.5pt + luma(150))
#let accent = rgb("#1f4e79")

#set document(title: [RMFloppyEmulator manual], author: "Daniel Jameson")
#set page(paper: "a4", margin: (x: 2.2cm, top: 2.4cm, bottom: 2.4cm))
#set text(font: ("Libertinus Serif", "New Computer Modern", "DejaVu Sans Mono"), size: 10.5pt, lang: "en", region: "gb")
#set par(justify: true, leading: 0.6em, spacing: 1em)
#show link: set text(fill: accent)

// Code
#show raw: set text(font: ("DejaVu Sans Mono", "New Computer Modern"), size: 0.85em)
#show raw.where(block: true): it => block(fill: luma(245), inset: 7pt, radius: 3pt, width: 100%,
  text(size: 8pt, it))

// Tables: small, ruled, the header shaded; long cells wrap.
#set table(inset: (x: 5pt, y: 4pt), stroke: (x, y) => (top: if y <= 1 { 0.6pt } else { 0.3pt + luma(190) },
  bottom: 0.6pt))
#show table: set text(size: 8.5pt)
#show table: set par(justify: false)
#show table.cell.where(y: 0): set text(weight: "bold")
#show figure.where(kind: table): set block(breakable: true)
#show figure: set block(above: 1em, below: 1em)
#show figure.caption: none  // the documents' pictures have no captions
#set table.cell(align: left)

// Headings
#set heading(outlined: true)
#show heading: set text(fill: accent, font: ("Libertinus Serif", "New Computer Modern", "DejaVu Sans Mono"))
#show heading.where(level: 1): it => {
  pagebreak(weak: true)
  v(30%)
  align(center, text(size: 28pt, weight: "bold", it.body))
  pagebreak(weak: true)
}
#show heading.where(level: 2): it => {
  pagebreak(weak: true)
  block(below: 1.2em, text(size: 20pt, weight: "bold", it.body))
}
#show heading.where(level: 3): set text(size: 14pt)
#show heading.where(level: 4): set text(size: 12pt)
#show heading.where(level: 5): set text(size: 10.5pt)

// Title page
#page(numbering: none, margin: 3cm)[
  #v(25%)
  #text(size: 34pt, weight: "bold", fill: accent, font: ("Libertinus Serif", "New Computer Modern", "DejaVu Sans Mono"))[RMFloppyEmulator]
  #v(0.4em)
  #text(size: 16pt)[A replacement for the MD1 disc unit of the Research Machines LINK 480Z]
  #v(2em)
  #text(size: 13pt)[Manual for firmware $version$]
  #v(0.3em)
  #text(size: 11pt, fill: luma(90))[$date$]
  #v(1fr)
  #set par(justify: false)
  #set text(size: 9pt, fill: luma(60))
  Copyright © 2026 Daniel Jameson. This manual is made from the project's documents,
  #link("https://github.com/drdpj/RMFloppyEmulator/tree/$ref$")[github.com/drdpj/RMFloppyEmulator], and is licensed
  under the Creative Commons Attribution-ShareAlike 4.0 International licence (CC BY-SA 4.0,
  #link("https://creativecommons.org/licenses/by-sa/4.0/")[creativecommons.org/licenses/by-sa/4.0]). The firmware and
  tools it describes are licensed under the GNU General Public License, version 3 or later. RM's ROMs and disc images
  are copyright and are not part of the project.
]

// Contents
#page(numbering: "i")[
  #show outline.entry.where(level: 1): it => {
    v(0.8em)
    strong(it)
  }
  #text(size: 20pt, weight: "bold", fill: accent)[Contents]
  #v(0.5em)
  #outline(title: none, depth: 3, indent: 1.2em)
]

#set page(numbering: "1", header: context {
  let here-page = here().page()
  let docs = query(heading.where(level: 2)).filter(h => h.location().page() <= here-page)
  if docs.len() > 0 and query(heading.where(level: 2)).filter(h => h.location().page() == here-page).len() == 0 {
    set text(size: 8.5pt, fill: luma(110))
    [RMFloppyEmulator $version$ #h(1fr) #docs.last().body]
  }
})
#counter(page).update(1)

$body$
