# d2r-toml-editor — dynamically populated TOML editor plan

Status: R1 (2026-12-29). Repository and releases:
https://github.com/VTSTech/D2R-toml-editor (releases are tagged `R<n>`;
`R0` was the first skeleton commit, `R1` the tagged release).

Target: Windows x64, cross-compiled from Linux with mingw-w64
(`mingw-x64.cmake`, same pattern as the plugin projects). The portable
core and its tests also build and run natively.

This plan covers a standalone C app that sweeps a D2R `d2rloader` config
folder, discovers every `*.toml` file under it, and presents them in a
tabbed browser. Each tab lists all settings (tables and keys) of that
file; editing a value and saving rewrites that file in place, preserving
comments and layout.

## 1. Goal and scope

Goal: given a config root (found as described in section 3; the exe is
assumed to sit in the game folder),
the app recursively finds all `*.toml` files and shows one tab per file.
A tab lists every assignment of the file (dotted key path, value type,
value preview). Double-clicking (or selecting + Edit) a row opens a small
dialog for the new value; OK applies the edit to the in-memory model,
re-parses the file with libtoml to validate, and the file is marked
modified. A Save button (or save on close) writes the file atomically
(temp file in the same directory + rename). Unsaved edits are kept in
memory until saved.

Out of scope (v1): adding or removing files, keys, tables or array-of-
table elements; editing complex values (inline tables, multiline
strings); range/type validation beyond TOML re-parse.

## 2. Reference corpus (verified in this VM)

Facts established while drafting (no D2R install needed):

- All 38 workspace TOMLs plus the global `d2rloader.toml`
  (D2RCore/D2RLoader settings, found in the workspace research tree;
  39 files total) parse OK with libtoml
  (brglng/libtoml; its CMake target is `toml::toml`).
- Syntax used by the corpus:
  - `#` comments (standalone lines and trailing after values)
  - `[table]` headers, including dotted headers such as
    `[d2rcore.game_rules]`, `[d2rcore.developer.logs]`
  - `[[aot]]` array-of-tables (`ref/ruffdood/plugins/mapsense/patterns/patterns.toml`,
    `ref/ruffdood/plugins/playerx-scaling-tweaks/config/ruffneckk-playerx-scaling-tweaks.toml`)
  - multi-line arrays (arrays whose elements span several lines)
  - scalar values: booleans, integers, floats, strings (basic/literal,
    with `\` escapes)
  - arrays of strings/ints/bools, single- and multi-line
- No inline tables and no dotted keys (`a.b = v`) in the corpus, but
  libtoml supports them if they appear later.

Example files used as references:
- global `d2rloader.toml` (D2RCore + D2RLoader + backups + advanced + developer settings)
- `auction-house/plugin/auction-house.toml`
- `better-sort/better-sort.toml`
- `legacy169/legacy169.toml`
- `PluginSDK/examples/config-file/config-file-sample.toml`
- ruffdood plugin configs (auto-pickup, mapsense, playerx-scaling-tweaks, ...)

## 3. Decisions

- Language: C11 (strict), no C++ anywhere in the project.
- Build: CMake >= 3.28. Windows x64 target cross-compiled with the
  mingw-w64 toolchain via `mingw-x64.cmake` (the same pattern the plugin
  projects use); the portable core and the tests also build natively on
  Linux for `ctest`.
- TOML parser: libtoml (brglng/libtoml, MPL 2.0) via FetchContent, pinned
  to commit `ad9d34a7`. Its `src/toml.c` is compiled directly into the
  project (libtoml's own CMake links `pthread`, which on mingw would add
  a `libwinpthread-1.dll` runtime dependency the code does not need).
- UI: native Win32 (`windows.h` + comctl32 v6 through `app.manifest`).
  Main window with a tab control (one tab per discovered toml file),
  a report-style list view (columns Key / Type / Value, rows in document
  order), an edit popup, Save and Refresh buttons. One small `.exe`,
  no runtime DLLs beyond the Windows system libraries.
- Discovery: recursive scan of the config root for `*.toml`,
  sorted by path. A Refresh button rescans.
- CLI: `toml-editor [config-root]`. Without an argument the exe is
  assumed to live in the game folder: `d2rloader/config` next to the exe
  is tried first, then `./d2rloader/config` in the working directory,
  then the program asks for the folder. `--help` prints usage.
- Save: edit-in-place (see section 5).

## 4. Project layout

    toml-editor/
      CMakeLists.txt
      mingw-x64.cmake       cross toolchain file (win x64)
      README.md             usage, build, limits
      .gitignore            build/, build-win/
      src/main.c            WinMain, CLI parsing, bootstrap
      src/util.c/.h         allocation helpers, string buffer, file IO, UTF-8<->UTF-16
      src/scan.c/.h         recursive directory scan for *.toml
      src/sourcemap.c/.h    build a source map from the file text (value
                            spans + the comment that documents each key)
      src/model.c/.h        parse + enumerate settings via libtoml
      src/edit.c/.h         apply an edit (splice new value text), validate;
                            basic-string decode/encode for in-place string edits
      src/winui.c/.h        Win32 UI (not unit-tested headless)
      src/splash.c/.h       3-second startup splash (GDI+ from an RCDATA resource)
      src/splash.jpg        the splash image (D2R logo, 800x450, from zockerheim.de)
      src/toml-editor.rc    manifest + version info + the splash image
      src/app.manifest      comctl32 v6 dependency (visual styles)
      tests/test_util.h     CHECK helpers
      tests/test_scan.c, test_sourcemap.c, test_edit.c
      tests/fixtures/config/...
      docs/PLAN.md

Fixtures: copies of `auction-house.toml`, `better-sort.toml`, the global
`d2rloader.toml`, the mapsense `patterns.toml` (132 array-of-table
elements) and the playerx config (`[[player-count.hotkeys]]`), a
synthetic file with array-of-tables + nested tables + a multi-line array,
and a nested subdirectory (recursion check).

## 5. Edit-in-place design (the core)

A source map is built from the raw file text:

- Walk the text line by line. Track the current table path from
  `[table]` and `[[aot]]` headers (dotted header keys are joined with
  `.`; an `[[aot]]` header opens a new element scope).
- For each `key = value` assignment (outside comments), record an
  entry: the dotted key path, the value's start offset, the value's
  end offset, and a type hint.
- Scalar values end on the same line (string tokens end at their
  closing quote; escapes are skipped). Arrays extend until their
  brackets balance, so multi-line arrays get one span covering all
  their lines.
- Keys inside `[[aot]]` elements are addressed with an index, e.g.
  `player-count.hotkeys[0].keys` for
  `[[player-count.hotkeys]]` with `keys = "Shift+1"` inside.
- Blank lines and comment lines are left untouched.
- Comment blocks above a key (plus a trailing comment on its line) are
  recorded as the key's `comment` for the tooltip; a key without one
  gets the comment of its table header (the block above `[table]` /
  `[[array]]` plus its trailing comment). Each line's `#` and the one
  space after it are stripped, lines are joined with `\r\n`.

The model (libtoml) enumerates the same assignments; tests assert
that every assignment the model finds has a source-map entry (and
vice versa), and that source-map spans are inside the file bounds.

Applying an edit for a key replaces only the byte range
[value_start, value_end) with the new literal text (the user types a
raw TOML literal in the edit dialog, e.g. `true`, `45`, `"new"`,
`["a", "b"]`). After the splice the whole file text is re-parsed with
libtoml; if the parse fails, the edit is rejected (old text kept)
and an error is shown. Everything else in the file — comments,
blank lines, table headers, other keys — is byte-identical.

## 6. UI design (Win32)

Main window (`CreateWindowExW`, `WS_OVERLAPPEDWINDOW`, 1000x680), title
`VTSTech's toml-editor - d2rloader config`:

- Bottom band: a row with the status static (config root + file count),
  the Refresh and Save buttons; under it three centred footer lines,
  each on its own line: `Written by VTSTech` (muted), `www.vts-tech.org`
  and `github.com/VTSTech/D2R-toml-editor` (gold `SS_NOTIFY` statics
  that open the site / the repository when clicked). Above it a tab
  control filling the rest.
- Tab control (`SysTabControl32`): one tab per discovered file
  (label = relative path, `*` appended while the file has unsaved
  edits). A file that fails to parse still gets a tab; its rows show
  `?` as the type and editing is refused (the re-parse would fail).
- List view (`SysListView32`, `LVS_REPORT`, full-row select,
  double buffer). It is a child of the main window, not of the tab
  control (a tab control does not forward `WM_NOTIFY`, so double-click
  and custom-draw notifications would never arrive), and is positioned
  over the tab's display rectangle on `WM_SIZE`. Columns: Key / Type /
  Value. Rows = source-map entries in document order; the type comes
  from the libtoml model lookup; the value is the raw value text with
  line breaks collapsed for display.
- Editing by value type (double-click, Enter or F2 on a row):
  - boolean: a checkbox drawn into the Value cell (`NM_CUSTOMDRAW`,
    `CDRF_SKIPDEFAULT`); a click on it (hit-tested in the list subclass
    with `LVM_SUBITEMHITTEST`), Space or Enter toggles the value.
  - integer, float, string: an edit box (`ES_AUTOHSCROLL`, gold frame
    painted in `WM_NCPAINT`) opens on the Value cell, no prompt. Enter
    commits, Esc cancels, losing the focus commits. The commit/cancel
    messages are posted with the box's `HWND`, so a stale message from a
    closed box cannot act on a new one. A basic string edits as plain
    text without its quotes and is re-quoted with `edit_encode_basic_string`
    on commit; a literal or multi-line string edits as raw TOML.
  - anything else (arrays, dates): the modal edit popup (label with key
    path + type, multi-line edit control, OK / Cancel; Enter = OK,
    Shift+Enter = newline, Esc = Cancel).
  - Every edit goes through `app_apply_literal`: `edit_apply`, then a
    check that the value keeps its type (a float may be written as an
    integer), then the file is marked modified and the list reloads.
- Tooltips: hovering a Key cell whose key has a comment shows it in a
  custom dark tooltip window (gold edge, `CS_DROPSHADOW`) after 500 ms
  (`SetTimer` in the list subclass, `_TrackMouseEvent` hides it when the
  mouse leaves). The text is `SourceEntry.comment`: the comment lines
  above the key plus a trailing comment, or, when the key has none, the
  comment of its table header. A custom window instead of `LVS_EX_INFOTIP`
  so it is dark like the rest and shows whether or not the label is
  truncated.
- Splash: `src/splash.c` shows the D2R logo (`src/splash.jpg`, RCDATA
  resource 101, decoded with GDI+) for three seconds at startup, topmost
  and non-activating; a click dismisses it, and it is dismissed before a
  prompt it would cover.
- Save writes the current file through `util_write_file_atomic`.
  Refresh rescans (asks first if any file has unsaved edits). Closing
  the window with unsaved edits asks Save all / discard / cancel.
- Keyboard: Ctrl+S = Save, F5 = Refresh (accelerator table).
- When the config root does not exist at startup the program offers a
  folder picker (`SHBrowseForFolderW`) and rescans with the chosen
  folder, so the exe also works when started from anywhere.

Colour scheme (Diablo-esque, `C_*` in `src/winui.c`): warm near-black
background `#12100D`, list rows `#1C1812` with alternates `#211C15`,
header cells and button faces `#2E2619`, border `#6B5936`, parchment
values `#E0D5B8`, gold keys `#D4B45A`, muted types / status / inactive
tabs `#9A8A6A`, selected row `#4A3B1E` with `#FFE8B0` text. Nothing
uses the system light colours: tabs are `TCS_OWNERDRAWFIXED` and drawn
in `WM_DRAWITEM`, buttons are `BS_OWNERDRAW`, the list view and its
header have their Explorer theme removed (`SetWindowTheme(h, L"", L"")`)
so the custom colours apply, rows are coloured in `NM_CUSTOMDRAW`
(gold key / muted type / parchment value), header cells are
`HDF_OWNERDRAW` and drawn through the list subclass, the vertical
scrollbar is repainted in `WM_NCPAINT` after the system draws it, and
the title bars use `DWMWA_USE_IMMERSIVE_DARK_MODE`.

## 7. Build and tests

CMakeLists.txt:

- `cmake_minimum_required(VERSION 3.28)`, `project(toml-editor C)`
- `set(CMAKE_C_STANDARD 11)`, compile with `-Wall -Wextra`
- FetchContent for libtoml (pinned commit, `EXCLUDE_FROM_ALL`);
  `toml.c` is compiled into `toml_editor_core` (static library:
  util, scan, sourcemap, model, edit) so the tests can link it natively
- On `WIN32`: `toml-editor` GUI executable (`WIN32` subsystem) from
  `main.c`, `winui.c`, `manifest.rc`, linked to the core and
  `comctl32` `shell32` `gdi32` `user32`; `-static` with mingw so no
  libgcc/libwinpthread DLL is needed next to the exe
- `enable_language(RC)` only on Windows (the toolchain file sets
  `CMAKE_RC_COMPILER` to `x86_64-w64-mingw32-windres`)
- CTest targets, built only when not cross-compiling (no display
  needed):
  - `test_scan`: scan `tests/fixtures/config`, expect the fixture list
    (sorted, nested subdirectory included)
  - `test_sourcemap`: for each fixture, every assignment found by the
    libtoml model has a source-map span; specific checks on the
    synthetic file (array-of-tables indexing, multi-line array span,
    comment block + trailing comment, fallback to the header comment)
    and on the real files (auction-house, d2rloader comments)
  - `test_edit`: edit a scalar and a multi-line array in memory, the
    result re-parses, only the value bytes differ; invalid literal and
    unknown key are rejected; atomic file write round-trips; basic-string
    decode/encode (all escape kinds, unicode, round trip, spliced into a
    document)

Result (2026-12-29): 3/3 pass natively. The model / source-map
bijection holds on every fixture (6, 10, 82, 2, 694, 23 and 11
assignments); the first run caught a double free in the POSIX scanner
and a double-applied index in array-of-tables paths, both fixed.

Commands (from the project folder):

    # Windows x64 exe (cross)
    cmake -S . -B build-win -G Ninja -DCMAKE_TOOLCHAIN_FILE="$PWD/mingw-x64.cmake"
    cmake --build build-win

    # Native build + tests
    cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
    cmake --build build
    ctest --test-dir build --output-on-failure

## 8. Milestones

- M1: core (scan, source map, model enumeration, edit + validate)
  — headless tests. DONE (skeleton).
- M2: Win32 UI (tabs, list view, edit popup, save). Skeleton ran on
  Windows (2026-12-29). Added since, compile-verified and awaiting the
  next Windows run: the dark colour scheme, the re-parented list view,
  checkboxes for booleans, in-place editing of numbers and strings, the
  splash, key tooltips, the footer and the title.
- M3: polish (DPI-aware layout, Refresh semantics, parse-error
  reporting, atomic save hardening).

## 9. Open items / risks

- libtoml is a small parser; it handled the whole corpus, but if a
  future file fails to parse, revisit the parser choice.
- Path naming for array-of-tables elements is defined in section 5
  (`name[index].key`); confirm it feels right for the UI.
- Editing a multi-line array replaces the whole array with the
  literal typed in the popup (acceptable for v1; the value may be
  multi-line, it is spliced verbatim).
- The Win32 UI cannot be run in this VM (no wine); it is verified by
  the mingw compile and a DLL-import check only. VTSTech ran the first
  skeleton on Windows (2026-12-29, bright system colours reported);
  everything added since (dark scheme, re-parented list view, checkbox,
  in-place edit, splash, tooltips, footer) awaits a Windows run.
- Tooltip comment rule: a key inherits the table header's comment when
  it has none, so e.g. `auction-house.enabled` shows the header block
  ("The plugin does its own HTTP..."). Pure decoration lines such as
  `#====` are part of a block and show as written. Confirm this feels
  right on the real files.
- In-place edits are single-line; a basic string edited in place cannot
  gain a newline (`\n` typed there is escaped to a literal backslash-n).
- While the list's scrollbar thumb is dragged, the system's own light
  thumb shows until the button is released (the repaint happens on
  `WM_NCPAINT`).
- The splash image is a 800x450 downscale of a 1280x720 JPEG from
  zockerheim.de (VTSTech's pick); the first candidate (pngaaa.com) had
  its checkerboard baked in and was dropped.
- UTF-8 BOM: skipped by the source map.
- Not DPI-aware yet (manifest only requests comctl32 v6).
