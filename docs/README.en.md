# DxMap

*Deutsche Fassung: [README.md](../README.md)*

**Treemap of disk usage for the Atari ST/STE/TT/Falcon, Milan, Hades and FireBee**

DxMap shows where the space on a drive or in a folder goes. Every file is a rectangle
whose area matches its size; folders are nested rectangles. Big chunks stand out at a
glance. You may know the idea from WinDirStat, GdMap or KDirStat – DxMap brings it to
the Atari as a GEM program.

The name comes from `Dxreaddir()`, the MiNT call DxMap uses to read directories, and
*Map*.

> **Status: pre-release 0.5.0 for testing.** Tested under ARAnyM with XaAES,
> MagiC-on-Linux and Hatari (TOS 1.04 and a Falcon with TOS 4.04). New in 0.5.0: two-line
> status bar showing the entry under the mouse, legend and duplicate file search (so far
> only tested in Hatari). Real hardware is still missing (see [`todo.md`](todo.md), German). Feedback is welcome.

## Features

- Treemap in a resizable window with its own menu bar
- Colours by file type (programs, archives, pictures, music, texts, source code …),
  the colour of each type freely selectable; alternatively colour by file age
- Filter: show only one file type in colour, everything else light
- Free space of the drive as a separate, hatched tile
- Cushion shading from 256 colours, flat colours with 16 colours, patterns in
  monochrome and 4 colours
- Long file names under MiNT and MagiC
- Zoom into folders and back out, clickable path bar, zoom history (back/forward),
  selection with the cursor keys
- Outline around the folder of the selected file
- Windows *Largest files* (the 50 largest of the current view) and *Tree view*
  (folder tree with sizes and percentages), both linked to the treemap
- Legend of the file types (or age steps) with count, size and share; a click filters
- Find duplicate files (same size, CRC32, byte-by-byte check), sorted by wasted space
- Copy, move and delete files and whole folders with a right click
- Re-read a single folder instead of scanning everything again
- Exclusion list for folders that are never scanned (e.g. `U:\PROC` under MiNT)
- Search by file name, hits are marked in the treemap
- Export of the current view as a list (text file, semicolon separated)
- Two-line status bar with folder, path and size of the file under the mouse
- Iconify (AES 4.1) with a small treemap icon
- Correct sizes for files of 4 GB and more (MiNT with ext2 or hostfs, via `Fstat64`)
- Settings window, settings stored in `DXMAP.INF`
- Timing of the single phases (scan, sort, layout, draw)
- Works with the desktop (AV protocol): open a file, show it on the desktop, delete it
  via the desktop; folders can be handed over by `VA_START` or drag & drop
- Progress and cancel while copying, the window position is remembered
- User interface in English or German

## Requirements

| | |
|---|---|
| Operating system | TOS, EmuTOS, MiNT/FreeMiNT, MagiC |
| AES | any GEM AES; with a multitasking AES (XaAES, MagiC, N.AES) in a window next to other programs |
| CPU | 68000 and up, a special build for 68020–68060, and one for ColdFire (FireBee) – see *Download* |
| Colours | from 2 colours; cushion shading from 256 colours |
| Memory | about 32 bytes per file plus the name length; a scan of 60,000 files needs roughly 3 MB |

## How it works

**Scanning.** DxMap reads the chosen folder with all subfolders:

- under MiNT and MagiC with `Dopendir()`/`Dxreaddir()`, which returns name and file
  attributes in one call (if `Dxreaddir()` is missing, with `Dreaddir()` + `Fxattr()`);
  long names are supported, symbolic links and device files are skipped,
- under plain TOS with `Fsfirst()`/`Fsnext()` and 8.3 names.

The scan runs in time slices of 50 ms. In between the program stays usable, and **Esc**
cancels. Nodes and names live in a block allocator, i.e. in 32 KB blocks instead of
single `malloc()` calls.

**Layout.** The rectangles are split with the *squarified treemap* algorithm, which
produces tiles that are as square as possible. Areas with an edge below the *minimum
size* (default 2 pixels) are not split any further but drawn as one grey tile. This
saves a lot of time with big trees; those areas would only be pixel crumbs anyway. If
you want to see every single file, set the minimum size to 1.

**Drawing.** Everything goes through the VDI. When the window is resized, the layout
is recalculated once the size has not changed for 300 ms; until then the busy bee shows
that DxMap is working.

## Usage

### Start

DxMap opens a window and asks for the drive or folder with the file selector. You can
also pass a path as an argument, e.g. `DXMAP.PRG C:\GAMES`, or drop a folder on the
program icon. If DxMap is already running, it also accepts folders by `VA_START`
(dropping on the icon) and by drag & drop onto its window (MiNT/MagiC); for a file,
its folder is scanned.

### Mouse

| Action | Effect |
|---|---|
| Left click on a tile | select the file or folder; path and size appear in the status bar, the file's folder gets a dashed outline |
| Double click | zoom one level deeper, into the folder that contains the tile |
| Shift+double click on a file | open the file via the desktop (AV protocol) |
| Right click on a file | popup *Open / Show on desktop / Copy… / Move… / Delete / Delete via desktop / Re-read folder / Folder NAME …*; the last entry opens the folder popup for the file's folder |
| Right click on a grey folder tile, a folder outline or a folder in the path bar | folder popup *Re-read folder / Zoom in / Open on desktop / Copy… / Move… / Delete / Delete via desktop* (no file operations for the scanned folder itself) |
| Click in the path bar | jump straight to that folder |

For copy and move, the destination is chosen with cascading popups: drive → folder →
subfolder … with *"here"*, *".. Back"*, paging for long lists, *"Recent"* for the last
destination and *"File selector…"* for the normal file selector. DxMap asks before
overwriting and before deleting. The treemap is updated afterwards without a new scan.
While copying, the status bar shows the progress in percent; **Esc** cancels and the
partly written destination file is deleted.

**Folders** are copied, moved or deleted with all their contents. If the destination
folder already exists, DxMap asks whether to merge; files with the same name are then
replaced. Moving on the same drive just renames, otherwise DxMap copies and then deletes
the source. Before deleting, the alert shows the size and the number of files and
folders. The status bar counts the files done, **Esc** cancels. Afterwards DxMap re-reads
only the folders concerned.

### Working with the desktop

If an AV server is running (Thing, Jinnee, Gemini, TeraDesk, the MagiC desktop …), DxMap
registers with it. What the server supports appears in the right-click popup:

- **Open** – open the file with its assigned program (`AV_STARTPROG`), also by
  Shift+double click
- **Show on desktop** – open a desktop window on the folder with the file selected
  (`AV_XWIND`); for folders *Open on desktop*
- **Delete via desktop** – the desktop deletes the file or folder (`AV_DELFILE`); whether it ends
  up in a trash can depends on the desktop's settings

Without an AV server these entries are simply missing.

### Keys

| Key | Effect |
|---|---|
| **Ctrl+O** / **O** | open a folder (new scan) |
| **Ctrl+R** / **R** | refresh (scan the same folder again) |
| **Ctrl+E** | settings |
| **Ctrl+F** | find |
| **N** | next search hit |
| **Ctrl+L** | export list |
| **Esc** | cancel a running scan (the result is marked as incomplete) |
| **Return** | zoom one level deeper (like a double click) |
| **Backspace** | one level up |
| **Undo** / **Shift+Undo** | back / forward in the zoom history |
| **Clr/Home** | top level (the scanned folder) |
| **Cursor keys** | move the selection to the neighbouring tile |
| **Ctrl+G** | window *Largest files* |
| **Ctrl+B** | window *Tree view* |
| **Ctrl+D** | find duplicate files |
| **Ctrl+C** / **C** | cushion shading on/off |
| **G** | folder borders on/off |
| **A** | colour by age on/off |
| **L** | legend on/off |
| **F** | filter: popup with the file types at the mouse position |
| **+** / **−** | increase/decrease the minimum tile size |
| **T** | timing in the status bar on/off |
| **D** | window with the breakdown of the scan time (more detailed if **T** was on before the scan) |
| **Ctrl+I** / **H** / **?** | info window (version, copyright, short help) |
| **Ctrl+Q** / **Q** | quit |

### Menu

- **DxMap → Info…** (^I)
- **File → Open…** (^O), **Find…** (^F), **Export list…** (^L), **Settings…** (^E),
  **Quit** (^Q)
- **View → Colour mode** (^C, cushion shading with check mark), **Colour by age** (A),
  **Show free space**, **Filter…** (F), **Colours…**, **Refresh** (^R), **Zoom in**,
  **One level up**, **Back**, **Forward**, **Top level**, **Largest files** (^G),
  **Tree view** (^B), **Legend** (L), **Duplicate files…** (^D)

Info, settings and scan details open in their own windows instead of alert boxes. Under
MiNT and MagiC other programs keep running meanwhile.

### Largest files and tree view

**Largest files** lists the 50 largest files of the current view with path and size. A
click selects the file in the treemap, a double click zooms into its folder.

**Tree view** shows the scanned folder as a tree with the size and the share of the
parent folder. A click on **+**/**−** (or a double click) opens and closes a folder, a
click on a folder zooms the treemap there, a click on a file zooms into its folder and
selects it. The other way round, the tree follows the selection in the treemap. Both
windows can be scrolled and resized and stay open next to the main window; the
shortcuts work there as well.

### Legend

**View → Legend** (L) opens a small window of its own, so the main window keeps its size.
It lists the file types of the current view sorted by size, each with a colour box
(drawn like the tiles, on monochrome with the pattern), number of files, size and share;
below, the total. Types that do not occur in the view are left out, and the window fits
its height. With *Colour by age* on, the legend shows the age steps (up to 1 week …
older, no date).

A click on a type sets the filter to it (the line is inverted), a second click on the same
line or a click on the total removes it. The numbers follow zooming, re-reading and file
operations. On narrow screens (fewer than 60 characters) the count column is left out.
Whether the legend is open and where it is, DxMap keeps in `DXMAP.INF` (line
`legend=open,x,y`).

### Duplicate files

**View → Duplicate files…** (^D) looks for files with the same content in the current
view. To stay bearable even on an ST, DxMap works in stages and reads only what it must:

1. Same size – already known from the scan, nothing is read. Files under 1 KB and empty
   files are skipped.
2. CRC32 of the first 4 KB – separates most candidates with little reading.
3. CRC32 of the whole file.
4. Byte-by-byte comparison – only then is a file counted as a duplicate, so a chance
   checksum match can never produce a false hit.

Under MiNT, hard links (the same file under two names) are not counted as duplicates.
If more than 2 MB of candidates have to be checked, DxMap asks first and shows their
number and size – on an ST the search can then take a long time. The status bar shows the
progress during the search, **Esc** cancels it.

The result appears in a window of its own: a summary line at the top (groups and wasted
space), below it the groups sorted by wasted space (size × (count − 1)), each with its
files, the paths relative to the searched view. A click on a file selects it in the
treemap, a right click opens the file popup (copy, move, delete…). Deleted or moved files
drop out of the list, and so do groups left with a single file; a new scan clears the
window.

### Colours, age, filter and free space

**Colours…** opens a window with the twelve file types (programs, archives/disk images,
configuration, pictures, music/sound, video/animation, texts/documents, source code,
system/drivers/fonts, data, temporary/backup, no extension). For each type a popup list
selects one of twelve colours (grey, red, orange, yellow, yellow-green, green, turquoise,
cyan, sky blue, blue, violet, magenta). **Default** restores the defaults, **Save**
applies and stores them in `DXMAP.INF`. Files with an unknown extension keep the colour
calculated from their name.

**Colour by age** (A) colours by modification date: red up to 1 week, orange up to
1 month, yellow up to 6 months, yellow-green up to 1 year, green up to 2 years, cyan up to
5 years, blue older, grey without a date.

**Filter…** (F) shows only one file type (or *Unknown extension*) in colour; everything
else is drawn light. The status bar reports the number and total size of the filtered
files. *Show all* removes the filter.

**Show free space** (off by default): if a whole drive is scanned (e.g. `C:\`), the free
space appears as a hatched tile. The title then shows used and free space. For `U:\`
under MiNT and for single folders there is no such tile.

### Re-read folder, find, export

**Re-read folder** (right click) reads only this folder with its subfolders again; sizes
and sorting of the parent folders are adjusted. With long scans this saves a lot of time
when only a part has changed.

**Find…** (^F) opens a window with an input field. The search ignores upper/lower case
and finds file and folder names that contain the text. Hits get a yellow frame in the
treemap (monochrome: dashed), and so do grey folder tiles that contain hits. DxMap jumps
to the first hit; **N** goes to the next one. *Clear* removes the marks.

**Export list…** (^L) writes all folders and files of the current view into a text
file, one line per entry: `Bytes;Type;Path` with `D` for folders and `F` for files. The
file can be loaded into any spreadsheet.

### Settings

*File → Settings…* opens a window of its own:

- **Show folder borders** – folders get a 1 pixel frame
- **Cushion shading (colour mode)** – only selectable from 256 colours
- **Minimum size** – popup list 1 to 16 pixels (1 = every file on its own)
- **Language** – *Automatic*, *Deutsch* or *English*; takes effect right after *OK* or
  *Save*. *Automatic* follows the `_AKP` cookie, on TOS without the cookie (1.x–3.x) the
  country code in the TOS header: German for a German or Swiss German code, English
  otherwise. When switching, menu, title and status bar are rebuilt; open windows such
  as *Colours* or *Info* close and come back in the new language when opened again
- **Count hidden files** – applies to the next scan
- **Do not scan** – exclusion list, separated by `;`. An entry with `:` or `\` is a full
  path (`U:\PROC`), otherwise a folder name that is skipped everywhere (`.git`).
  Default: `U:\PROC;U:\KERN;U:\DEV`

**OK** applies, **Cancel** discards, **Save** applies and writes `DXMAP.INF` to the
directory DxMap was started from, including position and size of the main window. If
the file exists, only the window position (and that of the legend) in it is updated when you quit. The file is
read at start and is a simple text file:

```
; DxMap settings
dirs=1
cushions=1
hidden=1
minpx=2
agecolor=0
free=0
lang=0
exclude=U:\PROC;U:\KERN;U:\DEV
win=40,60,560,300
legend=1,420,40
color0=0
color1=1
...
color11=11
```

`lang=0` is automatic, `1` German, `2` English.

### Title, path and status bar

At the top of the window, below the menu bar, is the path bar, e.g.
`C:\ > GAMES > DEMOS`. Every part can be clicked; if the path is too long, middle parts
are replaced by `...`.

The window title shows the displayed folder with its total size and the number of files
and folders in it, e.g. `DxMap: C:\GAMES  (12.3 MB, 8459 files, 1009 folders)`. After
zooming in, the numbers refer to the zoomed folder.

The status bar at the bottom of the window has two lines. It shows the file or folder
under the mouse, otherwise the selection (as in GdMap):

```
  12.3 MB  DEMOS\
 504.6 KB  ATARI\SCREENS\INTRO.PI1
```

The upper line is the folder directly in the current view that contains the entry, the
lower line the entry itself with its path from that folder, each with its size. During
the scan the upper line shows the number of files and folders; messages (result of a
file operation, minimum size …) appear in the upper line, the entry then below with its
full path. Without a selection it shows the scan time. With **T** the timings for scan,
sort, layout and drawing plus the number of tiles are added at the top right.

## Download

Ready-made programs are available under
[Releases](https://github.com/ragnar76/dxmap/releases), as one ZIP archive per CPU:

| Archive | for |
|---|---|
| `dxmap-<version>-68000.zip` | any 68000 and up (ST/STE, TT, Falcon, Milan, Hades, EmuTOS …) |
| `dxmap-<version>-68020-060.zip` | 68020–68060 (TT, Falcon, Hades, Milan, ARAnyM) |
| `dxmap-<version>-coldfire.zip` | ColdFire V4e (FireBee) |

Each archive contains a folder `DXMAP` with the program `DXMAP.PRG`, this manual in
English (`README.MD`) and German (`LIESMICH.MD`), and the licence text (`LICENSE.TXT`).

## Building

You need the m68k-atari-mint cross toolchain with

- [MiNTLib](https://github.com/freemint/mintlib)
- [GEMlib](https://github.com/freemint/gemlib)
- WinDom 2.0.1 (`libwindom`)
- LDG (`libldg`)

```sh
make            # builds build/dxmap.prg, build/dxmap020.prg and build/dxmapcf.prg
make dist       # plus the release archives in dist/ (one ZIP per CPU)
make clean
```

Object files go to `build/68000`, `build/020` and `build/cf`, one folder per CPU;
`make` recompiles only changed files. The menu and all windows are built in code, there
is no RSC file. The source is in `src/`:

| File | Contents |
|---|---|
| `dxmap.h` | shared types, macros, variables and functions |
| `main.c` | start, event loop, keyboard and mouse, window geometry |
| `scan.c` | tree nodes, memory pool, reading folders, (re-)scanning |
| `layout.c` | squarified treemap: cells and folder frames |
| `draw.c` | colours, cushions, drawing the window, path bar, status bar, title |
| `menu.c` | own menu bar inside the window |
| `view.c` | zoom and history, selection, search, filter, colour by age, free space |
| `lists.c` | list windows (largest files, tree view) and export |
| `legend.c` | legend window: file types or age steps with count, size, share |
| `dup.c` | duplicate file search (size, CRC32, byte comparison) and result window |
| `settings.c` | language, settings and colour windows, DXMAP.INF |
| `fileops.c` | file and folder operations: popups, destination, copy, move, delete |
| `desktop.c` | AV protocol, VA_START, drag & drop |
| `textwin.c` | text windows (info, scan details) |
| `util.c` | small helpers: sizes, paths, names, alerts |

Other folders: `docs/` (this manual, open items), `build/` and `dist/` (build results,
not in the repository).

## Copyright and licence

Copyright © 2026 Bernd Mueller

DxMap is free software: you can redistribute it and/or modify it under the terms of the
**GNU General Public License** as published by the Free Software Foundation, either
**version 3** of the License, or (at your option) any later version. The full text is in
the file [`LICENSE`](LICENSE).

DxMap is distributed in the hope that it will be useful, but **without any warranty**;
without even the implied warranty of merchantability or fitness for a particular
purpose. File operations (copy, move, delete) are at your own risk.

DxMap is statically linked against **WinDom** (© the WinDom authors, GNU LGPL 2.1), the
**GEMlib** and the **MiNTLib**. Their licences apply to their parts; since the complete
source of DxMap is public, the programs can be relinked against modified versions of
these libraries at any time.
