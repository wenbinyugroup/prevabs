# AGENTS.md

## Project Overview

PreVABS is a C++ preprocessing tool for VABS and SwiftComp. It builds cross-section geometry and generates input files for structural analysis.

- **Language**: C++11
- **Build System**: CMake (minimum 3.14)
- **Dependencies**:
  - Gmsh SDK (manual install, located via `$Gmsh_ROOT`)
  - git submodule `extern/cpp-terminal`
  - [Clipper2](https://github.com/AngusJohnson/Clipper2) (pulled via CMake
    FetchContent on first configure, pinned to a commit after the 2.0.1
    release; requires network access)
- **Test Framework**: [Catch2](https://github.com/catchorg/Catch2) (unit, single-header v3.x), CTest (integration)

## First Principles

Use first-principles thinking. Do not assume that I always clearly understand what I want or how to achieve it. Stay cautious and start from the fundamental needs and problems. If the motivation or goal is unclear, stop and discuss it with me.

---

## Build and Dependencies

### Source Dependency Bootstrap

PreVABS vendors `cpp-terminal` as the git submodule
`extern/cpp-terminal`. The top-level `CMakeLists.txt` builds it with
`add_subdirectory(extern/cpp-terminal)` and links
`cpp-terminal::cpp-terminal`, so there is no separate manual install step for
this dependency.

Before building from source, ensure submodules are present:

```bash
# Fresh clone
git clone --recursive <repo-url>

# Existing clone
git submodule update --init --recursive

# Refresh only cpp-terminal
git submodule update --init --recursive extern/cpp-terminal
```

After pulling new commits from the main repository, rerun
`git submodule update --init --recursive` so `extern/cpp-terminal` matches the
submodule commit pinned by PreVABS.

Clipper2 is pulled via CMake `FetchContent`, pinned to a commit after the
`Clipper2_2.0.1` release (includes upstream's initialization fix for
triangulation error #1052; see the `GIT_TAG` comment in `CMakeLists.txt`).
The first `cmake ..` invocation requires network access to GitHub.
Subsequent configures reuse the cached download under `build_msvc/_deps/`.
`InflatePaths(..., precision)` is called with a hard ceiling of **8**
(`kClipperPrecision` in `src/geo/offset_clipper2.cpp`); passing 9 throws
`Clipper2Exception("Precision exceeds the permitted range")`. The write-up
that originally documented this ceiling,
`local/issue-20260515-clipper2-airfoil-a0.md`, is missing from the repo (not
in the working tree or git history) — the rationale has not been re-verified
against the currently pinned commit.

### Windows (MSVC)

Each PowerShell build/test script has a `.cmd` wrapper of the same name next
to it (e.g. `tools\build-msvc.cmd`) that forwards all arguments to
`pwsh -NoProfile -ExecutionPolicy Bypass -File <script.ps1>`. This gives a
short, Linux-like invocation that works from any shell (cmd.exe, PowerShell,
git-bash) without needing to change the machine's PowerShell execution
policy. Use the `.cmd` form below; call `pwsh -File <script.ps1>` directly
only if you need to bypass the wrapper.

```bash
# Full rebuild (cleans and rebuilds)
tools\build-msvc.cmd full

# Fast rebuild (incremental)
tools\build-msvc.cmd fast

# Clean build directory
tools\build-msvc.cmd clean
```

The executable will be in `build_msvc\Release\prevabs.exe`.

### WSL (Windows Subsystem for Linux)

Build the Windows MSVC executable from WSL. Delegates to `build-msvc.ps1`
via `powershell.exe` (available in WSL by default on Windows 10/11).

```bash
# Full clean build
bash tools/build-wsl.sh full

# Incremental rebuild (default)
bash tools/build-wsl.sh fast

# Remove build directory
bash tools/build-wsl.sh clean
```

The executable will be at `build_msvc\Release\prevabs.exe` (Windows path).

### Linux/macOS

```bash
# Using the provided script
./tools/build_linux_64.sh

# Or manual CMake build
mkdir build && cd build
cmake ..
make
```

### Running Tests

**Unit tests (Catch2):**

```powershell
# Windows: full clean build and run (from repo root)
test\build-unit-tests.cmd full -Run

# Incremental rebuild and run
test\build-unit-tests.cmd fast -Run

# Clean build directory
test\build-unit-tests.cmd clean
```

The test executable is at `test\unit\build_msvc\Release\test_geo.exe`.

**Manual cmake build (Linux / fallback):**

```bash
cd test/unit
mkdir build && cd build
cmake ..
cmake --build . --config Release
./Release/test_geo
```

**Common Catch2 commands:**
```bash
./test_geo                      # Run all tests
./test_geo "[geo]"              # Run tests with tag [geo]
./test_geo "[geo][offset]"      # Run offset-specific tests
./test_geo "test name"          # Run test matching "test name"
./test_geo -s                   # Show successful assertions
./test_geo -l                   # List all test cases
```

**Integration tests (CTest):**

Each test directory under `test/integration/` has an `INDEX.txt`:

```
main
- case1.xml
- case2.xml

support
- materials.xml
```

`main` lists input files to run; `support` lists files preserved during clean.
Every case runs `prevabs -i <xml> --hm` with a 15-second timeout.

Test names follow `<dir>/<case>`, e.g. `t1_strip/strip`.

```powershell
# Run all integration tests (from repo root)
test\run-integration-tests.cmd

# Run a subset — "t1" matches all t1_strip/* cases
test\run-integration-tests.cmd -Filter t1

# Run one specific case (exact match via regex anchor)
test\run-integration-tests.cmd -Filter "t1_strip/strip$"

# Clean generated outputs (keeps INDEX.txt and listed source files)
test\run-integration-tests.cmd clean
test\run-integration-tests.cmd clean -Filter t6
```

The `vabs` mode bypasses CTest and runs `prevabs -i <case>.xml --hm -e` directly
for every `main` case, executing VABS, then summarises pass/fail in
`test/integration/build_msvc/vabs-report.md`. A case PASSes only when prevabs
exits 0 **and** VABS wrote `<case>.sg.K` (prevabs exits non-zero when VABS
exits non-zero, but VABS sometimes prints an error and exits 0, so the output
file is checked too); otherwise it is reported as `BUILD-FAIL`, `VABS-FAIL`,
or `TIMEOUT`.

```powershell
# Execute VABS for every case and summarise
test\run-integration-tests.cmd vabs

# Execute VABS only for t1_strip cases (Filter is a regex on "<dir>/<case>")
test\run-integration-tests.cmd vabs -Filter t1
```

Or call CTest directly (after the script has run once to configure the build directory):

```powershell
ctest --test-dir test\integration\build_msvc --output-on-failure
ctest --test-dir test\integration\build_msvc -R t1        # filter by name regex
ctest --test-dir test\integration\build_msvc -L t1_strip  # filter by label
```

**Examples:**

The examples runner discovers cases from `share/examples/*/meta.json`. It uses
the metadata `run_command` when present; otherwise it runs the first XML input
as `prevabs -i <input>.xml --hm`.

```powershell
# Run all examples (from repo root)
share\examples\run-examples.cmd

# Run examples whose directory name matches the regex
share\examples\run-examples.cmd -Filter airfoil

# Execute VABS for every example and verify its generated result
share\examples\run-examples.cmd -e

# Execute VABS for one example
share\examples\run-examples.cmd -e -Filter "ex_box$"
```

The report is written to `share/examples/examples-report.md`, with full
per-example output under `share/examples/example-logs/`. In `-e` mode, a case
passes only when VABS reports successful completion and freshly writes its
mode-specific result (`.sg.K`, `.sg.ELE`, or `.sg.fi`). The script exits with
code 1 if any case fails, times out, or has invalid metadata.

Adding a new test: create the directory, add `INDEX.txt` with the `main`/`support` sections,
and drop the XML input file in. No script changes needed — CMakeLists.txt picks it up automatically.

---

## Configuration Files

PreVABS reads optional JSON config files that set persistent run parameters
(distinct from the per-model XML input). Fields are merged across levels, with
later levels overriding earlier ones field by field:

1. Built-in defaults (`AppConfig` in `include/globalVariables.hpp`)
2. `<executable-dir>/prevabs.json`
3. `~/.prevabs.json` (user home; Windows `%USERPROFILE%`)
4. `<input-file-dir>/.prevabs.json`
5. `--config <path>` (explicit file, highest file layer)
6. CLI flags (e.g. `--gmsh-verbosity`) — applied last

A missing config file is silently skipped; a file that exists but fails to parse
(or a `--config` path that does not exist) is reported via `pui::warn` and
ignored. Loading is implemented in `include/AppConfigIO.hpp` and wired in
`src/main.cpp`.

Schema (see `prevabs.example.json`; all fields optional):

```json
{
  "numerics": { "tol": 1e-12, "geo_tol": 1e-9 },
  "output":   { "log_level": 2, "gmsh_verbosity": 2 },
  "tools":    { "vabs": "VABS", "swiftcomp": "SwiftComp", "gmsh": "gmsh" },
  "paths":    { "material_db": "" },
  "gmsh":     { "general": { "Mesh.ColorCarousel": 2 }, "homogenization": { "Mesh.SurfaceFaces": 1 } }
}
```

- `tools.*` — executable command name or absolute path for each solver / gmsh.
  A bare name is resolved via `PATH`; an absolute path is used verbatim.
- `paths.material_db` — full path to a material-database xml read on **every**
  run. This is the configurable form of the built-in `<exe-dir>/MaterialDB.xml`
  default; when set, a missing file is an error. It does **not** replace the
  input's `<include><material>` database, which is still read independently.
- `gmsh` — Gmsh `.opt` options grouped into sub-sections `general` /
  `homogenization` / `recovery`, each a map of raw option name → value (numbers
  as-is, strings quoted). `writeGmshOpt` emits `general` + the current-mode
  section, verbatim. Options merge per-key across config levels. PreVABS does
  not validate names/values; an invalid option is surfaced by Gmsh itself when
  the `.opt` is loaded (only with `--visualize`).

The **default** Gmsh view options are not hard-coded: they ship in
`share/prevabs.json`, copied next to the executable (by the CMake post-build
step for dev builds, and by `release.yml` for packages). Since the exe-dir
`prevabs.json` is config level 2, they load through the normal `loadAppConfig`
merge into `config.app.gmsh`; higher config levels override per-key. Emptying
the `gmsh` section (or deleting the shipped `prevabs.json`) makes PreVABS write
an empty `.opt`, so it will not override a user's own Gmsh settings.

---

## Documentation

The Sphinx user manual lives under `doc/user/` (source in
`doc/user/source/`, config in `doc/user/source/conf.py`). Its Python
dependencies (`sphinx`, `myst-parser`, `pydata-sphinx-theme`, etc.) are
pinned via the root-level `pyproject.toml` / `uv.lock`, managed with
[uv](https://docs.astral.sh/uv/).

```bash
# From repo root: create/update .venv from pyproject.toml + uv.lock
uv sync

# Build the HTML docs (output is gitignored)
uv run sphinx-build -b html doc/user/source doc/user/_build/html
```

Open `doc/user/_build/html/index.html` to view the result. `doc/user/requirements.txt`
is a legacy plain-pip fallback; prefer `uv` so the resolved versions match
`uv.lock`.

`doc/dev/` is a separate Doxygen-based developer manual (`Doxyfile`), unrelated
to the Sphinx/uv setup above.

---

## Code Style Guidelines

- Encourage **modularity** and **reusability** in code design.
- Discourage **monolithic** code design.
- Avoid one giant function/file.
- When creating new functions, classes, modules, etc., start from simplest possible implementation, and gradually add features. **Do not overengineer**.
- Use comments to annotate key steps in the code.

- When developing new functions, make use of existing functions as much as possible. Avoid reinventing the wheel.

- When proposing modifications or refactoring plans, you must follow these rules:
  - Do not provide compatibility or workaround-based solutions.
  - Avoid over-engineering; follow the shortest path to implementation while still adhering to the first-principles requirement.
  - Do not introduce solutions beyond the requirements I provided (e.g., fallback or downgrade strategies), as they may cause deviations in business logic.
  - Ensure the logical correctness of the solution; it must be validated through end-to-end reasoning.

### General Rules

- **C++ Standard**: C++11 (set in CMakeLists.txt)
- **Indentation**: 2 spaces (no tabs)
- **Line endings**: Unix-style LF (configure your editor)
- **Max line length**: ~80 characters (soft guideline)
- **No commented-out dead code**: Remove dead code; git history preserves it

### Naming Conventions

| Element | Convention | Example |
|---------|------------|---------|
| Classes | PascalCase with 'P' prefix | `PModel`, `PDCELVertex`, `PBaseline` |
| Structs | PascalCase | `LoadCase`, `LocalState` |
| Member variables | Underscore prefix (always) | `_name`, `_global_mesh_size` |
| Global variables | Lowercase with underscores | `debug`, `i_indent`, `config` |
| Functions/methods | camelCase | `initialize()`, `buildGmsh()` |
| Constants | Uppercase with underscores | `SINGLE_LINE` |
| Files | Match class name | `PModel.cpp`, `PModel.hpp` |

### File Organization

```
include/          # Header files (.hpp)
src/              # Source files (.cpp)
  cs/             # Cross-section related
  geo/            # Geometry related
  io/             # Input/output related
  gmsh/           # Gmsh interface
test/
  unit/           # Unit tests (Catch2)
  integration/    # Integration tests (full pipeline runs)
```

### Numeric Constants

- Use the project-level `PI` from `globalConstants.hpp` — never re-define locally
- `PI` must be defined with full double precision: `3.141592653589793`
- Prefer `std::acos(-1.0)` if in doubt

### Logging

- Use `PLOG` from `plog.hpp` for **developer/debug** output: internal state,
  geometry details, source-location traces. Goes to `*.debug.log` and (when
  `--debug phase`+ is set) the console.
- Severity levels: `trace`, `debug`, `info`, `warning`, `error`, `fatal`
- For routine internal step logging prefer `PLOG(debug)` over `PLOG(info)` —
  `info` level should be reserved for messages a user would also benefit from.

### User UI

- Use `pui::*` from `pui.hpp` for **user-facing** terminal output: stage
  progress, success markers, user-level warnings/errors, banners.
- Functions: `pui::info` (`==>`), `pui::success` (`OK`), `pui::warn` (`!!`),
  `pui::error` (`xx`), `pui::title` (bold banner).
- Stream form: `PUI_INFO << "loading " << n << " points";`
- `info`/`success`/`title` go to stdout, `warn`/`error` to stderr (each with
  ANSI color when that stream is a TTY); all are mirrored to the user log file
  `*.log` without color codes.
- Rule of thumb:
  - "user wants to know what the program is doing" → `pui::info`
  - "developer wants to know internal state" → `PLOG(debug)`
- Do NOT call `pui::*` in tight loops or for fine-grained internal events;
  use `PLOG(debug)` instead.

### Issue Tracking

- When fixing an issue, document the issue and the fix in a markdown file in folder `local`.
- Name the file `local/issue-<yyyymmdd>-<short-summary>.md`.
