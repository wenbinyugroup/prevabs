# Change log

## Version 2.2

- 2.2.1 (unreleased)
  - **Fix**
    - **Laminate**: Fixed wrong material orientation (`theta1`) in a segment whose layup reduces to a single layer (all plies share one lamina and angle, e.g. `15:6`) and whose baseline bends or curves. Every element of such a segment got the same `theta1`, without any warning, so the stiffness of sections with anisotropic plies was wrong. Affects 2.1.0 through 2.2.0 (2.0 is correct): **recompute affected sections**. The mesh does not change, and neither do segments with two or more layers or the mass matrix.

- 2.2.0 (2026/12)
  - **Breaking**
    - **Exit code**: PreVABS now exits with a non-zero code when the solver run by `-e` exits non-zero, times out, or cannot be found. Such runs used to exit 0; scripts that relied on that now see a failure.
    - **Output**: Warnings (`!!`) and errors (`xx`) are now written to stderr instead of stdout. Progress messages stay on stdout, and the `*.log` file still contains everything.
    - **CLI**: `-v` is removed; use `--visualize`. An old command with `-v` now stops with an "argument was not expected" error.
    - **CLI**: `--ver` is renamed to `--solver-version`.
  - **New**
    - **CLI**: `-V`/`--version` prints the PreVABS version and exits; no input file is needed.

## Version 2.1

- 2.1.1 (2026/12)
  - **New**
    - **Laminate**: A warning now reports a dependent segment end that does not reach any dependency and is left free, with how to fix it (check the baseline extent, move the split point with `<split>`, or declare `free="head"`/`"tail"`). This typically appears when a two-end segment's default middle split falls outside the dependency. The segment is named as in the input (by its baseline if it has no name).
    - **Error reporting**: A segment whose offset or shell build fails now stops the run with an error naming the segment, instead of continuing with an empty offset and crashing later.
    - **Laminate**: A `<split>` point of a dependent segment must be an interior vertex of its baseline; any other point is now reported as an error.
  - **Fix**
    - **Closed laminate**: Fixed ply-to-ply connectors of a closed layered segment landing one or more vertices off when the offset ring starts at a different vertex (typically at an airfoil trailing-edge cusp). Outputs of affected models change, e.g. integration case `t9_airfoil/mh104_9webs`.
    - **Closed laminate**: Fixed build failures (`degenerate split`, Gmsh `Unknown curve 0`) caused by coincident offset vertices in a closed shell.
    - **Laminate**: An offset miter vertex at a sharp corner is now paired with the corner's base point instead of a far end of one of the adjacent segments. Ply cells near sharp corners and airfoil trailing edges change (typically a sliver triangle pair merges into one quad), e.g. integration cases `t9_airfoil/mh104*` and `t9_airfoil/gbox_le_on_spar`.
    - **Laminate**: The two halves of a split dependent segment no longer overwrite a user baseline named `<baseline>_2` (the later component used to get the wrong geometry or crash). A two-point baseline is now split at its midpoint instead of producing a zero-length half.
    - **Laminate**: Fixed a dependent segment ending on a point of a shared skin losing its contact and overlapping the dependency.
    - **Laminate**: Joint trimming no longer accepts an intersection beyond the other end of a short segment.
    - **Laminate**: Fixed layer caps keeping vertices past the cap when the layer curve wraps around (e.g. a D-spar skin around the leading edge).
    - **Offset**: Fixed a self-intersecting shell when the opposite side of an open offset collapses (a U-bend narrower than twice the thickness, e.g. a thin trailing edge).
    - **Geometry**: Fixed a dangling hole reference after splitting an edge of an inner ring (e.g. a web attached to the inner ring of a closed box).
    - **Fill**: A fill bound line is now trimmed at the inner surface of the skin it crosses, instead of whichever loop was searched last. A bound line that spans a region (crossing the same boundary near both of its ends) is trimmed at the crossing nearest each of its ends, instead of with head and tail swapped. A bound line shared by two fills is no longer added to the geometry twice (Gmsh used to fail with `Impossible to recover edge`).
    - **Arc**: `<side>` is now honoured for arcs defined by start point, end point and radius/curvature; it used to be treated as `right` regardless of input. Inputs that relied on the old behaviour (e.g. `left` + `cw`, which used to produce the major arc) now give a different geometry. The combinations are described in the user manual (Arc).

- 2.1.0 (2026/07)
  - **New**
    - **Offset**: Adopted the [Clipper2](https://github.com/AngusJohnson/Clipper2) polygon-offset library (pulled via CMake FetchContent) as the offset backend for multi-vertex curves.
    - **Layup**: Redesigned laminate placement into two orthogonal fields — `position` on `<baseline>` and `direction` on `<layup>`.
    - **Airfoil**: Allowed user-defined leading-/trailing-edge points and coordinate normalization for non-standard airfoil data.
    - **Meshing**: Exposed mesh-shape controls under `<general>`.
    - **Configuration**: Added a multi-level JSON config system, merged field-by-field. Configurable solver/gmsh executable paths, default material-database path, tolerances, and Gmsh view options.
    - **Gmsh output**: The written `.geo` is now self-loading — opening it in Gmsh also merges the matching `.msh` and `.opt`. Added per-element `theta1` (ply orientation, degrees) and `y2` local-axis-direction post-processing views to the `.msh`.
    - **UI**: Introduced a dedicated user-interface module (`pui`, backed by the `cpp-terminal` submodule) separating user-facing console output from developer logs; added tiered `--debug` phases.
  - **Fix**
    - **Airfoil offset**: Fixed numerous offset failures — thin trailing edge, leading-edge cusps, single-surface thickness scaling, and dropped-gap faces.
  - **Optimization**
    - **Tolerances**: Consolidated the geometric tolerance system into a single configurable, model-scale-aware scheme.
    - **DCEL**: Rewrote and reorganized the module; split model repositories; moved domain fields onto vertex/half-edge/face.
    - **Logging**: Standardized debug banners, stable DCEL ids, per-stage summaries, and warning thresholds.


## Version 2.0

- 2.0.1 (2026/05)
  - Improved developer debug logging: tiered `--debug` levels, standardized banners, stable DCEL element ids, DCEL crash dumps, per-stage summaries, and warning thresholds.

- 2.0.0 (2026/05)
  - **Logging**: Replaced Boost dependency with spdlog; migrated all messages to structured `plog` system; split user-facing and developer log streams; added write guard for log initialization.
  - **CLI**: Added `--nopopup` argument to suppress Gmsh popup windows.
  - **Geometry**: Refactored core geometry classes (`PDCELVertex`, baseline, segment, offset, join); rewrote DCEL (doubly connected edge list) module; refactored build-segment-area and join-segments logic.
  - **IO**: Refactored input/output module; added exception handling and loop guard for malformed input; fixed parsing of multiple numbers separated by multiple spaces; fixed parsing of `p1`, `p2`, `p3` fields; fixed lamina material concept definitions; fixed layups include block.
  - **Elements**: Added support for quadrilateral element type.
  - **Bug fixes**: Fixed point placement on airfoil line; fixed 2-cell construction for box cross-sections; fixed MH104 cross-section build; fixed `i_web` component build; fixed build-component logic; fixed geo/offset/intersect calculations; fixed build warnings.
  - **Build**: Added Ninja generator support; added Linux bash script for integration tests; fixed Linux build scripts; added Python environment for documentation.
  - **Testing**: Added Catch2 unit tests for geometry and IO modules; updated and expanded integration test cases.
  - **License**: Added license file.

## Version 1.6

- 1.6.0 (2024/11)
  - Added a new output file after creating the cross-section to store the mapping between material IDs and names.
  - Changed the gmsh linking to the shared library from the SDK.
  - Fixed the issue of unabling to run PreVABS without VABS dll.
  - Fixed the issue of not reading airfoil data properly on linux.
  - Fixed the issue of not skipping header rows of airfoil data.
  - Fixed the issue of not able to run the input without the "include" block.

## Version 1.5

- 1.5.1 (2022/10/27)
  - Fixed the issue of reading result of failure analysis of the new format with an extra line of load case label.
  - Added a new tag name for the root XML element: "sg".
  - Added a new input for output model dimension (for SwiftComp only).
  - Updated the writing function for 3D solid model (for SwiftComp only).
  - Changed the Gmsh plot option for strength ratios.

- 1.5.0 (2022/06/05)
  - Added a new type of line "airfoil", which can accept the file name of a standard airfoil data file.
  - Added new arguments for points defined on an airfoil line.
  - Added a new function to remove very short edges, very close vertices.
  - Added a new input of length tolerance for edge removal.
  - Added a new input to for multiple loading cases for dehomogenization and failure analysis.
  - Added a new input to include a file of loading cases for dehomogenization and failure analysis.
  - Added a new method to define an arc using two end points and a radius.
  - Added a new method to define a line by joining multiple lines.
  - Set the default line type to "straight", which can be omitted now.
  - Fixed the issue of overlapping/duplicated mesh verticies.

## Version 1.4

- 1.4.3 (2022/01/11)
  - Fixed the issue of plotting element stress and strain results.
  - Fixed the issue of plotting dehomogenization results with quadratic elements.
  - Added groups for different stress and strain plots.
  - Added alternative tag names for material strength properties.
  - Added visualization for initial failure analysis results.
  - Added a new example for initial failure analysis (ex_uh60a_f).
  - Simplifed and unified material strength inputs for different types of materials.
  - Updated the section of material strength property input in the documentation.

- 1.4.2 (2021/11/05)
  - Fixed an issue related with layer generation.

- 1.4.1 (2021/09/01)
  - Fixed an issue in assigning theta1 and theta3 for filling components.

- 1.4.0 (2021/06/16)
  - Added a new command option to run integrated VABS.
  - Added new inputs for the rotor blade specific parameterization.
  - Added new inputs for strength property of 'lamina' type materials.
  - Added new inputs for assigning orientations for filling materials.
  - Added a new input option for recover analysis in VABS. The default is linear beam theory.
  - Added a new input option for setting the tolerance used in geometric computation.
  - Added the capability of failure analysis using VABS.
  - Updated the logging system.
  - Changed the default element type to 'quadratic'.
  - Unified the input syntax of recovery/dehomogenization of VABS/SwfitComp.
  - Fixed the issue of incorrectly parsing numbers with more than one spaces between numbers.
  - Fixed an issue in transforming an arc defined by center, start and radius.

## Version 1.3

- 1.3.0 (2021/02/25)
  - Added a new capability to create base points using normalized parametric locations on a base line.
  - Added a new capability to assign local mesh size for filling components.

## Version 1.2

- 1.2.0 (2020/11/10)
  - Added a new capability to create layups from sublayups.
  - Added a new capability to create segments using normalized parametric locations on a base line.

## Version 1.1

- 1.1.1 (2020/10/28)
  - Fixed the problem of unable to read recover analysis result files on Linux.
  - Fixed a problem when the segment is too short while the laminate is too thick.
- 1.1.0 (2020/10/15)
  - Added a new format for the input file. Now baselines and layups data are merged into the main input file, to reduce the number of input files needed.
  - Added a new material type 'lamina' accepting four numbers for elastic properties.
  - Added default small numbers for elastic properties for isotropic materials.
  - Updated the fill-type component for non-structural mass.

## Version 1.0 (2019/07/01)

- Added capability to create quadratic triangle elements. In the main input file, under the xml element `<general>`, create a sub element `<element_type>` and set it to `quadratic` or `2`. Default is `linear`.
- Added a new output file `*.txt` storing all running messages.
- Changed one of the layup methods tag name from 'explict list' ('el') to 'layer list' ('ll').
- Fixed the crashing issue caused by zero number of layers.
- Fixed the bug that sectional loads were read and written to the distributed loads when doing recovery using VABS.
- Fixed the bug that local lamina data does not overwrite global data.

## Version 0.6 (2018/07/01)

- Added xml elements in the main input file for various options of VABS/SwiftComp execution.
- Added xml elements in the main input file for failure analysis of SwiftComp.
- Added a `<basepoints>` element in the baseline file. Now for simple shapes, users do not need to use an extra basepoint file, which can still be included for long point list.
- Added a material database file along with the executable. Now PreVABS will look for materials in this file by default.
- Changed Gmsh library to dynamic/shared library.

## Version 0.5 (2018/01/31)

- Added the capability to create nose mass in an airfoil type cross section.
- Added the post-processing function to visualize the recovered strains and stresses in Gmsh.

## Version 0.4 (2017/12/04)

- Added the capability to read stacking sequence code.
- Added the parameter to set the number of straight lines to approximate an arc or circle.
- Changed the Gmsh input file name to `*.msh`, where `*` is the cross section name.

## Version 0.3 (2017/11/27)

- Updated the manual.
- Changed the default behaviour of the command with input file specified only to preparing VABS input (without running VABS).
- Changed the element tag `<origin>` to `<translate>`. Now the two numbers in this element moves base points and base lines, instead of the origin.
- Changed the element tag `<rotation>` to `<rotate>`.
- Changed the 'level' of a segment from an element to an attribute, with default 1.
- Changed the 'layup_direction' of a segment from an element to an attribute of the layup, with default 'right'.
- Changed the material type 'engineering constants' to 'orthotropic'.
- Set the default element type as 'quadratic'.
- Set the default mesh size to the smallest layer thickness.

