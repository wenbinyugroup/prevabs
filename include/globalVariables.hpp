#pragma once

#include "globalConstants.hpp"

#include <map>
#include <string>
#include <vector>

namespace dcel { class PDCEL; }
class LayerType;
class Material;
class PModel;

extern bool scientific_format;

// ---------------------------------------------------------------------------
// Config sub-structs — grouped, persistent settings mapped 1:1 to JSON sections.
// ---------------------------------------------------------------------------

// External program commands. Empty or a bare name => resolved via PATH by the
// process launcher (execu.cpp); an absolute path is used verbatim.
struct ToolPaths {
  std::string vabs      = "VABS";
  std::string swiftcomp = "SwiftComp";
  std::string gmsh      = "gmsh";
};

// Default file locations applied on every run.
struct PathsConfig {
  // Default material database xml read on every run (full path to the .xml).
  // This is the configurable form of the built-in <exe-dir>/MaterialDB.xml
  // default; it does NOT replace the input's <include><material> database,
  // which is still read independently. Empty => use the built-in default.
  std::string material_db = "";
};

// Gmsh visualisation options, grouped into sections under the "gmsh" config
// key: "general" (always written) plus one per analysis type
// ("homogenization" / "recovery"). Each section maps a raw Gmsh option name to
// its formatted right-hand side (e.g. "0", "1.5", "\"text\""). writeGmshOpt
// emits the "general" section followed by the current mode's section; PreVABS
// does not validate the names or values. The defaults ship in the
// executable-dir prevabs.json (config level 2); emptying them yields a blank
// .opt so PreVABS does not override the user's own Gmsh settings.
using GmshOptionSections =
    std::map<std::string, std::map<std::string, std::string>>;

// ---------------------------------------------------------------------------
// AppConfig — persistent, user-tunable settings.
// These are the only fields that belong in a prevabs.json config file.
// ---------------------------------------------------------------------------
struct AppConfig {
  double tol            = 1e-12;          // intersection parameter tolerance
  // Initial geometry tolerance. Cross-section input replaces this with the
  // model-scale value before component geometry is built.
  double geo_tol        = 1e-9;
  int    log_level      = LOG_LEVEL_INFO;  // 0=trace…5=fatal (globalConstants.hpp)
  int    gmsh_verbosity = 2;              // 0=silent,1=errors,2=warnings,3=info,5=debug
  // External solver timeout in seconds. 0 = no timeout (default).
  // Set via prevabs.json to enable; CLI is unchanged.
  int    solver_timeout_s = 0;

  ToolPaths          tools;   // "tools" section
  PathsConfig        paths;   // "paths" section
  GmshOptionSections gmsh;    // "gmsh"  section (general / mode sections)
};

struct AdaptiveThicknessConfig {
  bool enabled = false;
  bool report_only = true;
  std::string mode = "linear";
  double safety = 0.90;
  int repair_base_padding = 0;
  int transition_base_count = 2;
  double min_half_thickness = 0.0;
  std::vector<std::string> target_segments;
};

// ---------------------------------------------------------------------------
// PConfig — full session configuration (CLI options + derived paths + AppConfig).
// Set once during startup; treated as read-only after processConfigVariables().
// ---------------------------------------------------------------------------
struct PConfig {
  // --- Input ---
  std::string main_input = "";   // full path as given on CLI
  std::string config_file = "";  // explicit config file from --config (optional)

  // --- Derived file paths (set by processConfigVariables, never user-settable) ---
  std::string file_directory    = "";
  std::string file_base_name    = "";
  std::string file_extension    = "";
  std::string file_name_geo     = "";
  std::string file_name_msh     = "";
  std::string file_name_opt     = "";
  std::string file_name_vsc     = "";
  std::string file_name_glb     = "";
  std::string file_name_lss_geo = "";
  std::string file_name_lss_msh = "";
  std::string file_name_lss_opt = "";
  std::string file_name_log     = "";
  std::string file_name_log_dev = "";

  // --- Tool selection ---
  AnalysisTool tool = AnalysisTool::VABS;
  bool integrated_solver = false;
  std::string tool_ver = "0";   // version string passed to the solver

  // --- Analysis mode ---
  AnalysisMode mode = AnalysisMode::Homogenization;

  // --- Execution / output ---
  bool execute   = false;
  bool plot      = false;
  bool no_popup  = false;   // suppress Gmsh FLTK window when --visualize is used
  DebugLevel debug_level = DebugLevel::off;
  SnapshotMode snapshot_mode = SnapshotMode::never;

  // --- Persistent numeric/output settings (may be overridden by config file) ---
  AppConfig app;

  // --- Explicit geometry repair options (XML controlled; off by default) ---
  AdaptiveThicknessConfig adaptive_thickness;

  // Layered per-layer-offset build path. XML <general>/<layered_offset>;
  // default ON. Env PREVABS_LAYERED_OFFSET overrides if set.
  bool layered_offset = true;

  // Method used to generate each per-layer boundary curve in the layered build:
  //   "dir" = offset the BASE curve by the cumulative thickness (true parallel
  //           offset; no compounding drift, consistent with the DIR pre-check
  //           in validatePerLayerOffsets).
  //   "seq" = offset the PREVIOUS layer curve by this layer's thickness
  //           (route-ii; angle-bisector-resampled at each input vertex).
  // XML <general>/<layer_offset_method>; default "dir".
  // Env PREVABS_LAYER_OFFSET_METHOD overrides if set.
  std::string layer_offset_method = "dir";

  // XML <general>/<offset_resample_mode>; "insert" preserves raw Clipper2
  // points, while "replace" rebuilds the run from calculated points.
  std::string offset_resample_mode = "insert";

  // Skip area construction over Clipper2 "dropped" base ranges (thin-region
  // workaround; see issue-20260521-skip-dropped-areas). XML
  // <general>/<skip_dropped_areas>; default OFF — the layered_offset build
  // path no longer needs the sliver-fan avoidance. Env
  // PREVABS_SKIP_DROPPED_AREAS overrides if set.
  bool skip_dropped_areas = false;

  // --- Derived display/option strings (set by processConfigVariables) ---
  // The executable command names live in app.tools (config file / --config).
  std::string tool_name    = "VABS";
  std::string msg_analysis = "";
  std::string vabs_option  = "";
  std::string sc_option    = "";

  // --- Convenience accessors (replace the old per-mode bool fields) ---
  bool isHomo()         const { return mode == AnalysisMode::Homogenization; }
  bool isDehomo()       const { return mode == AnalysisMode::Dehomogenization ||
                                       mode == AnalysisMode::DehomogenizationNL; }
  bool isFailStrength() const { return mode == AnalysisMode::FailureStrength; }
  bool isFailEnvelope() const { return mode == AnalysisMode::FailureEnvelope; }
  bool isFailIndex()    const { return mode == AnalysisMode::FailureIndex; }
  bool isRecovery()     const { return isRecoveryMode(mode); }
  bool isFailure()      const { return isFailureMode(mode); }
  bool isVABS()         const { return tool == AnalysisTool::VABS; }
  bool isSC()           const { return tool == AnalysisTool::SwiftComp; }
};

extern PConfig config;

// ---------------------------------------------------------------------------
// RuntimeState — mutable counters and handles that are NOT configuration.
// Managed by PModel; not serialized or set via CLI.
// ---------------------------------------------------------------------------
struct RuntimeState {
  int   gmsh_views = 0;
};

extern RuntimeState runtime;

// Whether the layered per-layer-offset build path is active. Reads
// config.layered_offset (XML <general>/<layered_offset>, default ON); the
// env var PREVABS_LAYERED_OFFSET overrides if set. Defined in
// src/cs/PBuildSegmentAreas.cpp.
bool useLayeredOffset();

// Whether to skip area construction over Clipper2 "dropped" base ranges.
// Reads config.skip_dropped_areas (XML <general>/<skip_dropped_areas>,
// default OFF); the env var PREVABS_SKIP_DROPPED_AREAS overrides if set.
// Defined in src/cs/PBuildSegmentAreas.cpp.
bool useSkipDroppedAreas();

// Per-layer offset boundary generation method: returns "dir" or "seq". Reads
// config.layer_offset_method (XML <general>/<layer_offset_method>, default
// "dir"); the env var PREVABS_LAYER_OFFSET_METHOD overrides if set. Defined in
// src/cs/PBuildSegmentAreas.cpp.
std::string layerOffsetMethod();

// ---------------------------------------------------------------------------
// Sub-structs passed explicitly to subsystems (no global dependency needed)
// ---------------------------------------------------------------------------

struct WriterConfig {
  AnalysisTool tool;
  bool         dehomo;        // recovery analysis flag
  std::string  tool_ver;      // tool version string (e.g. "2.2")
  std::string  file_name_vsc; // path to the .sg file
};

// Interface for material lookup used by domain objects during build.
struct IMaterialLookup {
  virtual LayerType* getLayerTypeByMaterialAngle(Material*, double) = 0;
  virtual ~IMaterialLookup() = default;
};

struct BuilderConfig {
  DebugLevel   debug_level = DebugLevel::off;
  AnalysisTool tool;
  double       tol;
  double       geo_tol;
  dcel::PDCEL*           dcel      = nullptr;
  IMaterialLookup* materials = nullptr;
  PModel*          model     = nullptr;

  BuilderConfig() = default;
  BuilderConfig(DebugLevel d, AnalysisTool t, double to, double gt,
                dcel::PDCEL* dcel_ptr, PModel* m)
      : debug_level(d), tool(t), tol(to), geo_tol(gt),
        dcel(dcel_ptr), model(m) {}
};
