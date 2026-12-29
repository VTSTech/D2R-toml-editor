<img width="986" height="673" alt="image" src="https://github.com/user-attachments/assets/c1d40da4-cc7c-4794-b384-02aa44c75098" />

# toml-editor

A small Win32 utility (C11, one `.exe`, no runtime DLLs) that edits every
`*.toml` under a D2R `d2rloader\config` folder in one window: one tab per
file, every setting of the file in a list, edited right in the list —
checkboxes for booleans, in-place editing for numbers and strings, a
multi-line popup for arrays.

Files are rewritten in place: comments, blank lines and table headers stay
exactly as they were, only the edited value's bytes change. Every edit is
re-parsed with [libtoml](https://github.com/brglng/libtoml) before it is
accepted (and checked to keep its type), so a typo cannot leave a config
that D2RLoader cannot read.

The window is Diablo-esque: warm near-black surfaces, keys in gold, values
in parchment, muted types, a dark title bar. Nothing uses the light system
colours. The D2R logo shows as a splash for three seconds at start (click
to dismiss); image from zockerheim.de.

The design is in [docs/PLAN.md](docs/PLAN.md).

## Usage

    toml-editor.exe [config-root]

Drop the exe into the game folder (`Diablo II Resurrected`). Without an
argument it opens `d2rloader\config` next to the exe, then
`.\d2rloader\config` in the working directory; when neither exists it asks
for the folder.

- One tab per toml file (the folder is scanned recursively); `*` in the
  tab label means unsaved edits.
- Columns: Key (dotted path), Type, Value (line breaks collapsed for
  display).
- How a value is edited depends on its type:
  - **boolean**: a checkbox in the Value column. Click it, or press Space
    or Enter on the row, to toggle.
  - **integer / float / string**: double-click the row (or press Enter or
    F2 on it) and an edit box opens on the value — no prompt. Enter
    commits, Esc cancels, clicking elsewhere commits. A string is shown
    without its quotes and re-quoted (and escaped) for you; a literal
    string (`'...'`) or a multi-line string is edited as raw TOML.
  - **anything else** (arrays, dates): the multi-line popup takes the new
    value as TOML text, e.g. `["a", "b"]`. Enter = OK, Shift+Enter =
    newline, Esc = cancel.
- Edits are checked when applied: the file must still parse and the value
  must keep its type (a float may be written as `1` for `1.0`); otherwise
  the edit is refused and the old value stays.
- Keys inside `[[array-of-tables]]` are shown as `name[index].key`, e.g.
  `player-count.hotkeys[0].keys`.
- Hover a Key cell: when the key has a TOML comment (the `#` lines above
  it, a comment after the value, or both) it shows as a dark tooltip
  after half a second. A key without a comment of its own shows the
  comment of its table header.
- Footer, each on its own centred line: `Written by VTSTech`,
  `www.vts-tech.org`, `github.com/VTSTech/D2R-toml-editor` (the two
  addresses open in the browser when clicked).
- Save (Ctrl+S) writes the current file through `<file>.tmp` in the same
  folder and then replaces the original. Refresh (F5) rescans the folder.
- A file that does not parse is listed with `?` types and cannot be
  edited until it is fixed (in a text editor) and refreshed.

## Build

Windows x64 executable, cross-compiled with mingw-w64 (the same pattern
as the plugin projects):

    cmake -S . -B build-win -G Ninja -DCMAKE_TOOLCHAIN_FILE="$PWD/mingw-x64.cmake"
    cmake --build build-win
    # -> build-win/toml-editor.exe

Native build with the headless tests (Linux; the UI is not built there):

    cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
    cmake --build build
    ctest --test-dir build --output-on-failure

The first configure fetches libtoml (pinned commit) with CMake
FetchContent.

## Limits

- Only existing values can be edited: no adding or removing keys,
  tables or files.
- The array popup takes raw TOML text: a multi-line array is replaced by
  exactly what you type there.
- In-place edits are single-line; a string value edited in place cannot
  gain a newline (the box has no way to type one, and `\n` typed there is
  escaped to a literal backslash-n).
- The list's scrollbar is repainted by the program after the system draws
  it; while you drag the thumb, the system's own light thumb shows until
  you let go.
- Not DPI-aware yet (the manifest only requests Common Controls v6).
