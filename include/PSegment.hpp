#pragma once

// Forward declarations first — before any includes — to break circular
// dependencies in the include chain.
class Baseline;
class LayerType;
class Layup;
class PArea;
namespace dcel { class PDCELVertex; }
namespace dcel { class PDCELFace; }
class PGeoLineSegment;
struct BuilderConfig;

#include "geo_types.hpp"
#include "adaptive_thickness.hpp"

#include <iosfwd>
#include <memory>
#include <string>
#include <vector>

/** @ingroup cs
 * A cross-sectional segment class.
 */
class Segment {
public:
  // Segment lifecycle is strictly ordered:
  // BaseReady -> OffsetReady -> ShellBuilt -> AreasBuilt.
  // offsetCurveBase() is idempotent while the segment remains OffsetReady;
  // build() and buildAreas() are single-use transitions.
  enum class LifecycleState {
    BaseReady,
    OffsetReady,
    ShellBuilt,
    AreasBuilt
  };

private:
  std::string _name;
  Baseline *_curve_base;
  std::unique_ptr<Baseline> _curve_offset;

  Layup *_layup;
  std::vector<std::unique_ptr<PArea>> _areas;
  std::vector<dcel::PDCELFace *> _layered_faces;
  // Layup offset side relative to the directed base curve:
  // "left" means positive offset from base start -> end,
  // "right" means negative offset.
  std::string _layupside;
  int _level;
  Segment *_prev, *_next;
  SVector3 _prev_bound, _next_bound;

  // Local material-axis selectors used when each PArea assigns face axes.
  // e1/e2 are interpreted relative to the area geometry created from this
  // segment:
  // - "baseline": tangent of the local base-side segment of the area
  // - "layup":    through-thickness connector from base side to offset side
  // - "normal":   cross-section normal (the global x1 direction)
  std::string _mat_orient_e1{"normal"};
  std::string _mat_orient_e2{"baseline"};

  // excluding vertices on the base curve and offset curve
  std::vector<dcel::PDCELVertex *> _prev_bound_vertices, _next_bound_vertices;
  std::vector<int> _prev_bound_indices, _next_bound_indices;
  dcel::PDCELFace *_face;
  int _free; // Free end. 0 (head) or 1 (tail)
  // How the input refers to this segment, for user messages (a split half's
  // own name is generated and does not appear in the input).
  std::string _input_ref;
  // One of the two halves a two-end dependent <segment> is split into.
  bool _split_half{false};
  dcel::PDCELVertex *_head_vertex_offset, *_tail_vertex_offset;
  BaseOffsetMap _base_offset_indices_pairs;
  // Per-offset-vertex origin tag, parallel to `_curve_offset->vertices()`.
  // `false` = raw Clipper2 vertex, `true` = synthesized by the open-path
  // base-vertex resample. Debug-only; consumed by `dumpBaseOffsetMapSvg`.
  std::vector<bool> _offset_vertex_resampled;
  // Debug-only snapshot of the Clipper2 raw run polyline taken right
  // before the open-path resample replaced every vertex. Empty when
  // resample didn't fire. Plotted as a topmost scatter overlay by
  // `dumpBaseOffsetMapSvg`.
  std::vector<SPoint2> _offset_pre_resample_raw_points;
  // Inclusive [lo..hi] ranges of base indices where Clipper2 produced no
  // genuine offset correspondence (skin locally absent). Forward-filled in
  // `_base_offset_indices_pairs` so the staircase walk stays in-bounds,
  // but `createIntermediateAreas` skips area creation in these ranges to
  // avoid sliver fans around the shared offset vertex.
  // See issue-20260521-skip-dropped-areas.md.
  std::vector<int> _dropped_base_ranges_lo;
  std::vector<int> _dropped_base_ranges_hi;
  bool _adaptive_variable_offset = false;
  // Phase-1 (plan-20260618-per-layer-offset-within-shell.md): the
  // base-offset-map debug dump moved out of `offsetCurveBase` to the end
  // of `buildAreas`, where the staircase has been authoritatively
  // re-derived from geometry. These carry the adaptive-thickness context
  // that `offsetCurveBase` computed, so the relocated `--debug geo` JSON
  // dump keeps its adaptive annotation.
  bool _used_adaptive_thickness = false;
  prevabs::geo::LinearAdaptiveThicknessPlan _adaptive_plan;
  LifecycleState _state{LifecycleState::BaseReady};

public:
  static int count_tmp;

  Segment(){};
  ~Segment();
  Segment(std::string name, Baseline *p_baseline, Layup *p_layup,
          std::string layupside, int level = 1)
      : _name(name), _curve_base(p_baseline),
        _layup(p_layup), _layupside(layupside), _level(level),
        _head_vertex_offset(nullptr), _tail_vertex_offset(nullptr) {
    _prev = nullptr;
    _next = nullptr;
    _prev_bound = SVector3(0, 0, 0);
    _next_bound = SVector3(0, 0, 0);
  }
  Segment(const Segment &) = delete;
  Segment &operator=(const Segment &) = delete;
  Segment(Segment &&other) noexcept;
  Segment &operator=(Segment &&other) noexcept;
  friend std::ostream &operator<<(std::ostream &, Segment *);
  void print();
  void printBaseOffsetLink();
  void printBaseOffsetPairs();

  std::string getName() { return _name; }
  Baseline *curveBase() { return _curve_base; }
  Baseline *curveOffset() { return _curve_offset.get(); }
  Layup *getLayup() { return _layup; }
  std::string getLayupside() { return _layupside; }
  int getLevel() { return _level; }
  int free() { return _free; }
  std::string inputRef() {
    return _input_ref.empty() ? "segment '" + _name + "'" : _input_ref;
  }
  bool isSplitHalf() { return _split_half; }
  // Returns +1 for "left" and -1 for "right" with respect to the directed
  // base curve. Invalid values assert via requireValidLayupSide().
  int layupSide();
  bool closed() const;

  std::string getMatOrient1() { return _mat_orient_e1; }
  std::string getMatOrient2() { return _mat_orient_e2; }

  dcel::PDCELVertex *getBeginVertex();
  dcel::PDCELVertex *getEndVertex();

  dcel::PDCELVertex *headVertexOffset() { return _head_vertex_offset; }
  dcel::PDCELVertex *tailVertexOffset() { return _tail_vertex_offset; }

  SVector3 getBeginTangent();
  SVector3 getEndTangent();

  Segment *prevSegment() { return _prev; }
  Segment *nextSegment() { return _next; }
  SVector3 prevBound() { return _prev_bound; }
  SVector3 nextBound() { return _next_bound; }
  std::vector<dcel::PDCELVertex *> &prevBoundVertices() {
    return _prev_bound_vertices;
  }
  std::vector<dcel::PDCELVertex *> &nextBoundVertices() {
    return _next_bound_vertices;
  }
  std::vector<int> &prevBoundIndices() { return _prev_bound_indices; }
  std::vector<int> &nextBoundIndices() { return _next_bound_indices; }
  BaseOffsetMap &baseOffsetIndicesPairs() { return _base_offset_indices_pairs; }

  dcel::PDCELFace *face() { return _face; }
  std::size_t areaCount() const { return _areas.size(); }
  std::size_t layerCount() const;

  // Material orientation selectors consumed during area construction.
  // Typical values are:
  // - e1: "normal" or "baseline"
  // - e2: "baseline" or "layup"
  void setMatOrient1(std::string orient) { _mat_orient_e1 = orient; }
  void setMatOrient2(std::string orient) { _mat_orient_e2 = orient; }

  void setCurveBase(Baseline *c) { _curve_base = c; }
  void setCurveOffset(Baseline *c);

  void addArea(PArea *);

  void setHeadVertexOffset(dcel::PDCELVertex *v) { _head_vertex_offset = v; }
  void setTailVertexOffset(dcel::PDCELVertex *v) { _tail_vertex_offset = v; }

  void setLevel(int level) { _level = level; }
  void setFreeEnd(int fe) { _free = fe; }
  void setInputRef(const std::string &ref) { _input_ref = ref; }
  void setSplitHalf(bool b) { _split_half = b; }
  void setPrevSegment(Segment *seg) { _prev = seg; }
  void setNextSegment(Segment *seg) { _next = seg; }
  void setPrevBound(SVector3 &bound) { _prev_bound = bound; }
  void setNextBound(SVector3 &bound) { _next_bound = bound; }
  void setPrevBound(double x1, double x2, double x3) { _prev_bound = SVector3(x1, x2, x3); }
  void setNextBound(double x1, double x2, double x3) { _next_bound = SVector3(x1, x2, x3); }
  void setPrevBoundVertices(std::vector<dcel::PDCELVertex *>);
  void setNextBoundVertices(std::vector<dcel::PDCELVertex *>);
  void setPrevBoundIndices(std::vector<int> indices) {
    _prev_bound_indices = indices;
  }
  void setNextBoundIndices(std::vector<int> indices) {
    _next_bound_indices = indices;
  }

  void setPDCELFace(dcel::PDCELFace *face) { _face = face; }

  // Build the offset curve once. Repeated calls before build() are no-ops.
  // `enable_adaptive_thickness` (default false) is the master switch for the
  // adaptive variable-offset path; when off, only the plain constant-thickness
  // offset runs regardless of the XML adaptive_thickness config.
  void offsetCurveBase(bool enable_adaptive_thickness = false);

  void build(const BuilderConfig &);
  void buildAreas(const BuilderConfig &);

private:
  // Adaptive variable-offset path of offsetCurveBase(). Returns true if it
  // produced the offset (members filled; `used_adaptive` set per outcome),
  // false on a hard failure (plan / variable offset failed) — on false the
  // caller aborts offsetCurveBase. See issue-20260623-offset-adaptive-
  // thickness-extract-and-gate.md.
  bool applyAdaptiveThicknessOffset(
      int side, bool &used_adaptive,
      prevabs::geo::LinearAdaptiveThicknessPlan &adaptive_plan);

  // Build the shell of a CLOSED segment as a true annulus: the base ring and
  // the offset ring stay separate closed loops, and `_face` is the material
  // region between them (outer boundary = the larger ring, inner hole = the
  // smaller ring). Which of base/offset is outer vs inner is decided from the
  // ring areas, so it works whether the layup sits inside or outside the base.
  // Called from build() when closed(); sets `_face` on success.
  void buildClosedShell(const BuilderConfig &bcfg);

  bool requireBaseDefinition(const char *caller) const;
  int requireValidLayupSide(const char *caller) const;
  bool requireOffsetCurve(const char *caller) const;
  bool requireStateAtLeast(
      LifecycleState minimum_state, const char *caller) const;
  bool requireExactState(
      LifecycleState expected_state, const char *caller) const;
  bool validateStateInvariants(const char *caller) const;
  void releaseOwnedResources();

  // Split the bound edge [vb, vo] parametrically by layup into layer vertices.
  // Splits DCEL edges in place. Returns the new intermediate vertices.
  std::vector<dcel::PDCELVertex *> splitBoundByLayup(
      dcel::PDCELVertex *vb, dcel::PDCELVertex *vo, const BuilderConfig &bcfg);

  // Search face boundary edges from v_prev for the intersection with ls_offset.
  // go_prev controls traversal direction (true = prev(), false = next()).
  // stop_vertex is the offset-bound endpoint that terminates this local
  // traversal (head uses offset.front(), tail uses offset.back()).
  // May split an edge. Returns the intersection vertex, or nullptr if not found.
  dcel::PDCELVertex *findLayerIntersectionOnFace(
      dcel::PDCELVertex *v_prev, dcel::PDCELFace *face,
      PGeoLineSegment *ls_offset, bool go_prev, dcel::PDCELVertex *stop_vertex,
      const BuilderConfig &bcfg);

  // Build layer vertices on an open bound by intersecting offset line segments
  // with the face boundary. v_start is the seed vertex; go_prev controls
  // traversal direction; stop_vertex selects the current offset-side boundary
  // endpoint. Returns the new layer vertices.
  std::vector<dcel::PDCELVertex *> buildOpenBoundLayerVertices(
      dcel::PDCELVertex *v_start, PGeoLineSegment *ls_base,
      bool go_prev, dcel::PDCELVertex *stop_vertex, const BuilderConfig &bcfg);

  // Section 1: compute beginning-bound layer vertices.
  // For closed segments, also fills first_bound_vertices.
  std::vector<dcel::PDCELVertex *> buildBeginningBound(
      std::vector<dcel::PDCELVertex *> &first_bound_vertices,
      const BuilderConfig &bcfg);

  // Section 2: create all intermediate areas and update prev_bound_vertices
  // and count.
  void createIntermediateAreas(
      std::vector<dcel::PDCELVertex *> &prev_bound_vertices,
      int &count, const BuilderConfig &bcfg);

  // Section 3: create and append the last (or only) area.
  void buildLastArea(
      const std::vector<dcel::PDCELVertex *> &prev_bound_vertices,
      const std::vector<dcel::PDCELVertex *> &first_bound_vertices,
      int count, const BuilderConfig &bcfg);

  // Phase-2a (plan-20260618-per-layer-offset-within-shell.md): when the
  // PREVABS_LAYERED_OFFSET flag is on, compute the route-i per-layer offset
  // curves + per-layer staircase maps for THIS segment and PLOG the three
  // exit checks (nesting within the shell, curve_n == shell offset, valid
  // maps). Pure validation — touches no DCEL — so the legacy area/layer
  // construction still runs and the mesh is unchanged. De-risks per-layer
  // curve generation in the production context (real layups, joins,
  // open/closed) before the DCEL tiling lands in Phase 2b.
  void validatePerLayerOffsets(const BuilderConfig &bcfg);
  bool buildLayeredOffsetAreas(const BuilderConfig &bcfg);
};
