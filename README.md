# ARMA Files Desktop

**English** | [Polski](README.pl.md)

A file manager for Linux that opens PDF documents, CAD drawings (DXF, DWG),
text files and spreadsheets **inside itself, in a new tab next to the
folder** — the way
[ARMA Files](https://github.com/arma-technology/arma-files) does it on Android.
It is [KDE Dolphin](https://apps.kde.org/dolphin/) with the PDF and CAD viewer
of ARMA Files ported to C++/Qt: the same measuring with snapping, the same
scale detection, the same comments.

![A DXF drawing in a tab, with its layers in the side panel](docs/screenshots/dxf-layers.png)

## Features

**Files in tabs**
- double click (or Enter) opens a PDF, a DXF/DWG drawing, an image, a text
  file or a spreadsheet in a new tab right after the folder; *Back* or closing the tab returns to the folder
- the side panel shows page pictures, layers, comments or the outline of a
  text while a file is open,
  and *Places* again for folders
- *Shift*+double click and *Open With* still open the usual application;
  *Open in Tab* is in the context menu of every file the viewer can show
- *Settings → Files in Tabs*: PDF, images, CAD drawings, text files and
  spreadsheets each open in a tab or in their application
- archives (ZIP, TAR…) open as folders; their files open in tabs too
  (read-only)
- file tabs are kept with the session; actions working on the hidden folder
  (select all, delete, rename…) are switched off while a file tab is active

**PDF** (pages drawn by PDFium — the engine of Chrome and of Android's
PdfRenderer)
- zoom up to 1024× that stays sharp: the visible part is rendered again at
  screen resolution
- search, including AutoCAD SHX texts (words that are only lines on the page)
- layers (optional content)
- comments: notes, outlined areas, photos pinned to the drawing, replies, *done*
  marks, moving and deleting; measurements can be added as dimension lines;
  everything is saved into the file and read by other PDF readers

**CAD drawings**
- DXF (text and binary, R12–2018) read natively; DWG converted with
  [LibreDWG](https://www.gnu.org/software/libredwg/)
- blocks, dimensions, hatches with patterns, line types and weights, texts,
  MTEXT, multileaders; layers with filter; light, dark and black-and-white
  background
- *Edit* opens the drawing in ARMA CAD, if it is installed

**Text and technical files**
- edited in the editor of Kate (KTextEditor) right in the tab: line numbers,
  colours, undo, search and replace; *Save* or Ctrl+S writes the file back
- Markdown shown formatted, *Edit* switches to the source; code,
  configuration and data (JSON, YAML, XML, INI, TOML, logs, diffs…)
- the encoding is recognised and kept — files from Polish Windows (CP1250)
  read and save correctly
- an outline in the side panel: Markdown headings, classes and functions

**Spreadsheets and tables**
- XLSX with sheet tabs, merged cells, bold, column widths and number formats
  (dates, percents, currencies); hidden sheets stay hidden
- CSV and TSV with the delimiter guessed (`;` from Polish Excel too)
- the selected cell shows its full content; search across all sheets

**Measuring** (PDF and CAD)
- snapping to ends, intersections, midpoints, centres and perpendiculars
- *Shift* along an axis with *axis × line* — the distance from a wall
- guides parallel or perpendicular to a chosen line
- scale from the file (AutoCAD viewports), from the title block ("SCALE 1:50"),
  from a list or by calibration; drawing units for CAD

![Measuring along an axis to a wall](docs/screenshots/measuring.png)

![Comments of a PDF: an outlined area with a reply, marked done](docs/screenshots/pdf-comments.png)

## Installing

Requirements: Debian 13 or MX Linux 25 with KDE Plasma 6 (KDE Frameworks 6.9 or
newer), and the Dolphin build dependencies.

```bash
git clone https://github.com/arma-technology/arma-files-desktop.git
cd arma-files-desktop
scripts/install-local.sh
```

The script installs the build dependencies (it asks for `sudo`), builds the
program into `~/.local/arma-files-desktop`, builds LibreDWG for DWG drawings
next to it (skip with `--no-dwg`), and adds *ARMA Files Desktop* to the menu.
The Dolphin of the system stays installed and stays the default file manager.
Both share Dolphin's settings, so keep them at the same version (the base is
named below).

## Relation to Dolphin

The branch `main` is Dolphin **25.12.3** with the changes of ARMA Files Desktop
on top. Almost all new code is in `src/sheet/` (PDF and CAD) and
`src/textview/` (text and tables), the rest are small
hooks in the tab and window code. Translations added by this project are in
`po-arma/` and are merged into Dolphin's at build time, so `po/` stays as KDE
publishes it. Moving to a newer Dolphin means applying the changes to the new
release; Dolphin 26.04 and newer need KDE Frameworks 6.23.

Bugs of ARMA Files Desktop belong here, not to KDE.

## Feedback

Report bugs and ideas in [Issues](https://github.com/arma-technology/arma-files-desktop/issues),
in English or Polish. For viewer bugs, the file that triggers the problem helps
most — if it can't be public, a description and the version are enough.

## Support

ARMA Files Desktop is free and open source. If it's useful to you, you can
support its development on [Ko-fi](https://ko-fi.com/armatechnology).

[![Support ARMA Files on Ko-fi](https://img.shields.io/badge/Ko--fi-support%20ARMA%20Files-FF5E5B?logo=ko-fi&logoColor=white)](https://ko-fi.com/armatechnology)

## License

Copyright © ARMA (the viewer and the changes), © The Dolphin Developers
(Dolphin).

This program is free software: you can redistribute it and/or modify it under
the terms of the [GNU Affero General Public License](https://www.gnu.org/licenses/agpl-3.0.html)
version 3 or (at your option) any later version. It is distributed without any
warranty.

The files keep their own licenses, given in their headers and in `LICENSES/`:
Dolphin is under GPL-2.0-or-later (parts LGPL), the new files of this project
under GPL-2.0-or-later. The program as a whole is under the AGPL because it
links [MuPDF](https://mupdf.com/) (AGPL-3.0), used for PDF layers, comments
and the lines of a page. Other components: PDFium through Qt PDF (BSD-3-Clause,
LGPL-3.0), LibreDWG (GPL-3.0-or-later, run as a separate program).

*Dolphin* is a trademark of KDE e.V.; ARMA Files Desktop is not made or
endorsed by KDE.
