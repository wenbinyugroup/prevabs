#include "PSegment.hpp"

#include "adaptive_thickness.hpp"
#include "Material.hpp"
#include "PArea.hpp"
#include "PBaseLine.hpp"
#include "dcel/PDCEL.hpp"
#include "dcel/PDCELFace.hpp"
#include "dcel/PDCELHalfEdgeLoop.hpp"
#include "dcel/PDCELUtils.hpp"
#include "dcel/PDCELVertex.hpp"
#include "PModel.hpp"
#include "debug/baseOffsetMapJson.hpp"
#include "debug/baseOffsetMapSvg.hpp"
#include "debug/segmentBuildDump.hpp"
#include "geo.hpp"
#include "globalVariables.hpp"
#include "overloadOperator.hpp"
#include "plog.hpp"
#include "utilities.hpp"
#include "variable_offset.hpp"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <iomanip>
#include <iostream>
#include <list>
#include <sstream>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

using namespace dcel;  // phase 0: DCEL types moved to namespace dcel

int Segment::count_tmp = 0;

namespace {

constexpr double kClosedBaselineCuspAngleThresholdDeg = 15.0;

void logSkippingSegmentAction(
    const char *caller, const std::string &segment_name,
    const std::string &reason) {
  if (config.debug_level >= DebugLevel::join) PLOG(debug) << "skipping " << caller << " for segment '"
              << segment_name << "': " << reason;
}

const char *toString(Segment::LifecycleState state) {
  switch (state) {
  case Segment::LifecycleState::BaseReady:
    return "BaseReady";
  case Segment::LifecycleState::OffsetReady:
    return "OffsetReady";
  case Segment::LifecycleState::ShellBuilt:
    return "ShellBuilt";
  case Segment::LifecycleState::AreasBuilt:
    return "AreasBuilt";
  }
  return "Unknown";
}

void deleteUnregisteredVertices(const std::vector<PDCELVertex *> &vertices) {
  std::unordered_set<PDCELVertex *> visited;
  for (PDCELVertex *vertex : vertices) {
    if (vertex == nullptr) {
      continue;
    }
    if (!visited.insert(vertex).second) {
      continue;
    }
    if (!vertex->isRegistered()) {
      delete vertex;
    }
  }
}

bool adaptiveThicknessTargetsSegment(const std::string &segment_name) {
  if (!config.adaptive_thickness.enabled) return false;
  if (config.adaptive_thickness.report_only) return false;
  if (config.adaptive_thickness.mode != "linear") return false;

  const auto &targets = config.adaptive_thickness.target_segments;
  if (targets.empty()) return true;
  return std::find(targets.begin(), targets.end(), segment_name)
         != targets.end();
}

std::vector<SPoint2> toPoint2List(
    const std::vector<PDCELVertex *> &vertices) {
  std::vector<SPoint2> points;
  points.reserve(vertices.size());
  for (PDCELVertex *vertex : vertices) {
    points.push_back(SPoint2(vertex->y(), vertex->z()));
  }
  return points;
}

std::vector<double> cumulativeArcLengths(
    const std::vector<PDCELVertex *> &vertices) {
  std::vector<double> arc_lengths;
  arc_lengths.reserve(vertices.size());
  double s = 0.0;
  for (std::size_t i = 0; i < vertices.size(); ++i) {
    if (i > 0) {
      const double dy = vertices[i]->y() - vertices[i - 1]->y();
      const double dz = vertices[i]->z() - vertices[i - 1]->z();
      s += std::sqrt(dy * dy + dz * dz);
    }
    arc_lengths.push_back(s);
  }
  return arc_lengths;
}

bool firstDroppedRange(
    const std::vector<int> &lo,
    const std::vector<int> &hi,
    int *repair_lo,
    int *repair_hi) {
  const std::size_t n = std::min(lo.size(), hi.size());
  for (std::size_t i = 0; i < n; ++i) {
    if (lo[i] >= 0 && hi[i] >= lo[i]) {
      *repair_lo = lo[i];
      *repair_hi = hi[i];
      return true;
    }
  }
  return false;
}

prevabs::geo::LinearAdaptiveThicknessPlan makeAdaptiveThicknessPlan(
    const std::string &segment_name,
    const std::vector<PDCELVertex *> &base_vertices,
    double design_half_thickness,
    int repair_lo,
    int repair_hi) {
  prevabs::geo::LinearAdaptiveThicknessInput input;
  input.segment_name = segment_name;
  input.base_count = static_cast<int>(base_vertices.size());
  input.repair_lo = repair_lo;
  input.repair_hi = repair_hi;
  input.design_half_thickness = design_half_thickness;
  input.safety = config.adaptive_thickness.safety;
  input.repair_base_padding =
      config.adaptive_thickness.repair_base_padding;
  input.transition_base_count =
      config.adaptive_thickness.transition_base_count;
  input.min_half_thickness = config.adaptive_thickness.min_half_thickness;
  input.arc_lengths = cumulativeArcLengths(base_vertices);
  return prevabs::geo::buildLinearAdaptiveThicknessPlan(input);
}

void assignVariableOffsetResult(
    const prevabs::geo::VariableOffsetResult &variable,
    Baseline *offset_curve,
    BaseOffsetMap *pairs,
    std::vector<bool> *offset_vertex_resampled,
    std::vector<SPoint2> *offset_pre_resample_raw_points,
    std::vector<int> *dropped_base_ranges_lo,
    std::vector<int> *dropped_base_ranges_hi) {
  for (const SPoint2 &point : variable.offset) {
    offset_curve->addPVertex(new PDCELVertex(0.0, point.x(), point.y()));
  }
  *pairs = variable.id_pairs;
  offset_vertex_resampled->assign(variable.offset.size(), false);
  offset_pre_resample_raw_points->clear();
  dropped_base_ranges_lo->clear();
  dropped_base_ranges_hi->clear();
}

void logClosedBaselineCuspIfAny(
    Baseline *baseline,
    const std::string &segment_name,
    double total_thickness) {
  if (baseline == nullptr || !baseline->isClosed()) {
    return;
  }

  double min_angle_rad = 0.0;
  int cusp_vertex_index = -1;
  if (!baseline->findMinimumInteriorAngle(min_angle_rad, cusp_vertex_index)) {
    return;
  }

  const double min_angle_deg = min_angle_rad * 180.0 / PI;
  if (min_angle_deg >= kClosedBaselineCuspAngleThresholdDeg) {
    return;
  }

  PDCELVertex *cusp_vertex = baseline->vertices()[cusp_vertex_index];
  std::ostringstream oss;
  oss << "closed baseline '" << baseline->getName()
      << "' for segment '" << segment_name
      << "' has cusp-like minimum interior angle "
      << min_angle_deg << " deg at vertex " << cusp_vertex_index;
  if (cusp_vertex != nullptr) {
    oss << " " << cusp_vertex->printString();
  }
  oss << "; offset thickness " << total_thickness
      << " will run with cusp-sensitive handling";
  PLOG(info) << oss.str();
}



std::string faceLabel(PDCELFace *face, PModel *model) {
  if (face == nullptr) {
    return "nullptr";
  }

  (void)model;
  return face->displayLabel();
}




void logVertexEdgeRing(
    PDCELVertex *vertex, PModel *model, const std::string &prefix) {
  if (vertex == nullptr) {
    PLOG(error) << prefix << ": vertex=nullptr";
    return;
  }

  PLOG(error) << prefix << ": vertex=" << vertex->printString();
  if (vertex->edge() == nullptr) {
    PLOG(error) << prefix << ": edge ring is empty";
    return;
  }

  PDCELHalfEdge *start = vertex->edge();
  PDCELHalfEdge *he = start;
  int iter = 0;
  do {
    if (he == nullptr) {
      PLOG(error) << prefix << ": encountered nullptr half-edge in ring";
      return;
    }
    if (++iter > kDCELLoopHardCap) {
      PLOG(error) << prefix
                  << ": edge ring walk exceeded "
                  << kDCELLoopHardCap << " steps";
      return;
    }

    std::ostringstream line;
    line << prefix
         << ": outgoing[" << (iter - 1) << "] "
         << he->source()->printString()
         << " -> " << he->target()->printString()
         << " | face=" << faceLabel(he->face(), model)
         << " | loop=" << (he->loop() ? "set" : "nullptr");
    PLOG(error) << line.str();

    if (he->twin() == nullptr) {
      PLOG(error) << prefix << ": outgoing[" << (iter - 1)
                  << "] has nullptr twin";
      return;
    }
    he = he->twin()->next();
  } while (he != nullptr && he != start);

  if (he == nullptr) {
    PLOG(error) << prefix << ": edge ring terminated at nullptr next";
  }
}




void logMissingHalfEdgeBetween(
    const std::string &caller, const std::string &segment_name,
    PDCELVertex *source, PDCELVertex *target, const BuilderConfig &bcfg) {
  PLOG(error) << "Segment::" << caller
              << ": findHalfEdgeBetween returned nullptr"
              << " for segment '" << segment_name << "'"
              << ", source="
              << (source ? source->printString() : "nullptr")
              << ", target="
              << (target ? target->printString() : "nullptr");
  logVertexEdgeRing(
      source, bcfg.model,
      "Segment::" + caller + ": source edge ring for segment '"
          + segment_name + "'");
}

std::size_t countLoopSteps(PDCELHalfEdge *start) {
  if (start == nullptr) {
    return 0;
  }

  std::size_t count = 0;
  PDCELHalfEdge *he = start;
  do {
    if (he == nullptr) {
      throw std::runtime_error("countLoopSteps: encountered nullptr half-edge");
    }
    if (count >= static_cast<std::size_t>(kDCELLoopHardCap)) {
      throw std::runtime_error(
          "countLoopSteps: DCEL loop exceeded "
          + std::to_string(kDCELLoopHardCap) + " iterations");
    }
    ++count;
    he = he->next();
  } while (he != start);

  return count;
}

} // namespace

std::ostream &operator<<(std::ostream &out, Segment *s) {
  if (scientific_format) {
    out << std::scientific;
  }
  out << std::setw(16) << s->_name << std::setw(16) << s->_curve_base->getName()
      << std::setw(32) << s->_layup->getName() << std::setw(16) << s->_layupside
      << std::setw(8) << s->_level;
  return out;
}

Segment::~Segment() {
  releaseOwnedResources();
}

Segment::Segment(Segment &&other) noexcept
    : _name(std::move(other._name)),
      _curve_base(other._curve_base),
      _curve_offset(std::move(other._curve_offset)),
      _layup(other._layup),
      _areas(std::move(other._areas)),
      _layered_faces(std::move(other._layered_faces)),
      _layupside(std::move(other._layupside)),
      _level(other._level),
      _prev(other._prev),
      _next(other._next),
      _prev_bound(other._prev_bound),
      _next_bound(other._next_bound),
      _mat_orient_e1(std::move(other._mat_orient_e1)),
      _mat_orient_e2(std::move(other._mat_orient_e2)),
      _prev_bound_vertices(std::move(other._prev_bound_vertices)),
      _next_bound_vertices(std::move(other._next_bound_vertices)),
      _prev_bound_indices(std::move(other._prev_bound_indices)),
      _next_bound_indices(std::move(other._next_bound_indices)),
      _face(other._face),
      _free(other._free),
      _input_ref(std::move(other._input_ref)),
      _split_half(other._split_half),
      _head_vertex_offset(other._head_vertex_offset),
      _tail_vertex_offset(other._tail_vertex_offset),
      _base_offset_indices_pairs(std::move(other._base_offset_indices_pairs)),
      _offset_vertex_resampled(std::move(other._offset_vertex_resampled)),
      _dropped_base_ranges_lo(std::move(other._dropped_base_ranges_lo)),
      _dropped_base_ranges_hi(std::move(other._dropped_base_ranges_hi)),
      _adaptive_variable_offset(other._adaptive_variable_offset),
      _used_adaptive_thickness(other._used_adaptive_thickness),
      _adaptive_plan(std::move(other._adaptive_plan)),
      _state(other._state) {
  other._curve_base = nullptr;
  other._layup = nullptr;
  other._prev = nullptr;
  other._next = nullptr;
  other._face = nullptr;
  other._head_vertex_offset = nullptr;
  other._tail_vertex_offset = nullptr;
  other._areas.clear();
  other._layered_faces.clear();
  other._adaptive_variable_offset = false;
  other._state = LifecycleState::BaseReady;
}

Segment &Segment::operator=(Segment &&other) noexcept {
  if (this == &other) {
    return *this;
  }

  releaseOwnedResources();

  _name = std::move(other._name);
  _curve_base = other._curve_base;
  _curve_offset = std::move(other._curve_offset);
  _layup = other._layup;
  _areas = std::move(other._areas);
  _layered_faces = std::move(other._layered_faces);
  _layupside = std::move(other._layupside);
  _level = other._level;
  _prev = other._prev;
  _next = other._next;
  _prev_bound = other._prev_bound;
  _next_bound = other._next_bound;
  _mat_orient_e1 = std::move(other._mat_orient_e1);
  _mat_orient_e2 = std::move(other._mat_orient_e2);
  _prev_bound_vertices = std::move(other._prev_bound_vertices);
  _next_bound_vertices = std::move(other._next_bound_vertices);
  _prev_bound_indices = std::move(other._prev_bound_indices);
  _next_bound_indices = std::move(other._next_bound_indices);
  _face = other._face;
  _free = other._free;
  _input_ref = std::move(other._input_ref);
  _split_half = other._split_half;
  _head_vertex_offset = other._head_vertex_offset;
  _tail_vertex_offset = other._tail_vertex_offset;
  _base_offset_indices_pairs = std::move(other._base_offset_indices_pairs);
  _offset_vertex_resampled = std::move(other._offset_vertex_resampled);
  _dropped_base_ranges_lo = std::move(other._dropped_base_ranges_lo);
  _dropped_base_ranges_hi = std::move(other._dropped_base_ranges_hi);
  _adaptive_variable_offset = other._adaptive_variable_offset;
  _used_adaptive_thickness = other._used_adaptive_thickness;
  _adaptive_plan = std::move(other._adaptive_plan);
  _state = other._state;

  other._curve_base = nullptr;
  other._layup = nullptr;
  other._prev = nullptr;
  other._next = nullptr;
  other._face = nullptr;
  other._head_vertex_offset = nullptr;
  other._tail_vertex_offset = nullptr;
  other._areas.clear();
  other._layered_faces.clear();
  other._adaptive_variable_offset = false;
  other._state = LifecycleState::BaseReady;

  return *this;
}

void Segment::releaseOwnedResources() {
  _areas.clear();
  _layered_faces.clear();

  if (_curve_offset != nullptr) {
    deleteUnregisteredVertices(_curve_offset->vertices());
    _curve_offset.reset();
  }
  _face = nullptr;
  _head_vertex_offset = nullptr;
  _tail_vertex_offset = nullptr;
  _adaptive_variable_offset = false;
  _used_adaptive_thickness = false;
  _state = LifecycleState::BaseReady;
}

bool Segment::requireBaseDefinition(const char *caller) const {
  const bool valid = (_curve_base != nullptr && _layup != nullptr);
  if (valid) {
    return true;
  }

  const std::string message =
      std::string("Segment::") + caller
      + " requires both base curve and layup for segment '"
      + _name + "'";
  PLOG(error) << message;
  assert(valid && "Segment requires both base curve and layup");
  return false;
}

int Segment::requireValidLayupSide(const char *caller) const {
  if (_layupside == "left") {
    return 1;
  }
  if (_layupside == "right") {
    return -1;
  }

  // A segment's side is always 'left' or 'right'. The XML-level sugar
  // (direction="both", <baseline position=...>) is fully resolved in the
  // reader into plain left/right begin segments, so it never reaches here as a
  // side value; a different value indicates an internal invariant violation.
  const std::string message =
      std::string("Segment::") + caller
      + " requires internal layup side 'left' or 'right' but got '"
      + _layupside + "' for segment '" + _name
      + "' (direction='both' / <baseline position> are resolved in the reader)";
  PLOG(error) << message;
  assert(false && "Invalid segment layup side");
  return 0;
}

bool Segment::requireStateAtLeast(
    LifecycleState minimum_state, const char *caller) const {
  if (static_cast<int>(_state) >= static_cast<int>(minimum_state)) {
    return true;
  }

  const std::string message =
      std::string("Segment::") + caller + " requires state >= "
      + toString(minimum_state) + " but current state is "
      + toString(_state) + " for segment '" + _name + "'";
  PLOG(error) << message;
  assert(static_cast<int>(_state) >= static_cast<int>(minimum_state));
  return false;
}

bool Segment::requireExactState(
    LifecycleState expected_state, const char *caller) const {
  if (_state == expected_state) {
    return true;
  }

  const std::string message =
      std::string("Segment::") + caller + " requires state "
      + toString(expected_state) + " but current state is "
      + toString(_state) + " for segment '" + _name + "'";
  PLOG(error) << message;
  assert(_state == expected_state);
  return false;
}

bool Segment::validateStateInvariants(const char *caller) const {
  if (!requireBaseDefinition(caller)) {
    return false;
  }

  const bool offset_ready = (_curve_offset != nullptr);
  const bool shell_built = (_face != nullptr);
  const bool areas_built = !_areas.empty() || !_layered_faces.empty();

  bool valid = true;
  switch (_state) {
  case LifecycleState::BaseReady:
    valid = !offset_ready && !shell_built && !areas_built;
    break;
  case LifecycleState::OffsetReady:
    valid = offset_ready && !shell_built && !areas_built;
    break;
  case LifecycleState::ShellBuilt:
    valid = offset_ready && shell_built && !areas_built;
    break;
  case LifecycleState::AreasBuilt:
    valid = offset_ready && shell_built && areas_built;
    break;
  }

  if (valid) {
    return true;
  }

  std::ostringstream oss;
  oss << "Segment::" << caller << " violates lifecycle invariants for segment '"
      << _name << "'"
      << " [state=" << toString(_state)
      << ", has_offset=" << offset_ready
      << ", has_face=" << shell_built
      << ", areas=" << _areas.size()
      << ", layered_faces=" << _layered_faces.size() << "]";
  PLOG(error) << oss.str();
  assert(valid && "Segment lifecycle invariants violated");
  return false;
}

bool Segment::requireOffsetCurve(const char *caller) const {
  if (!requireStateAtLeast(LifecycleState::OffsetReady, caller)) {
    return false;
  }
  return validateStateInvariants(caller);
}

void Segment::print() {
  std::cout << "segment: " << _name << std::endl;
  std::cout << "prev segment: ";
  if (_prev) {
    std::cout << _prev->getName() << std::endl;
  } else {
    std::cout << "nullptr" << std::endl;
  }
  std::cout << "prev bound vector: " << _prev_bound << std::endl;
  std::cout << "prev bound vertices: " << std::endl;
  for (int i = 0; i < _prev_bound_vertices.size(); ++i) {
    std::cout << " " << _prev_bound_vertices[i];
    for (int vi : _prev_bound_indices) {
      if (i == vi) {
        std::cout << " - layer interface";
      }
    }
    std::cout << std::endl;
  }

  std::cout << "next segment: ";
  if (_next) {
    std::cout << _next->getName() << std::endl;
  } else {
    std::cout << "nullptr" << std::endl;
  }
  std::cout << "next bound vector: " << _next_bound << std::endl;
  std::cout << "next bound vertices: " << std::endl;
  for (int i = 0; i < _next_bound_vertices.size(); ++i) {
    std::cout << " " << _next_bound_vertices[i];
    for (int vi : _next_bound_indices) {
      if (i == vi) {
        std::cout << " - layer interface";
      }
    }
    std::cout << std::endl;
  }
  std::cout << std::endl;
}

void Segment::printBaseOffsetLink() {
  if (!requireOffsetCurve("printBaseOffsetLink")) {
    logSkippingSegmentAction(
        "printBaseOffsetLink", _name, "offset curve is not ready");
    return;
  }

  std::vector<int> link_to_offset(
      _curve_base->vertices().size(), 0);
  for (const BaseOffsetPair &pair : _base_offset_indices_pairs) {
    if (pair.base >= 0
        && pair.base < static_cast<int>(link_to_offset.size())) {
      link_to_offset[pair.base] = pair.offset;
    }
  }

  std::cout << "\nsegment " << _name << std::endl;
  std::cout << "base vertices: " << _curve_base->vertices().size() << std::endl;
  std::cout << "offset vertices: " << _curve_offset->vertices().size() << std::endl;
  std::cout << "base vertex -- link to, offset vertex\n";
  for (std::size_t k = 0; k < link_to_offset.size(); k++) {
    std::cout << k << ": " << _curve_base->vertices()[k]
    << " -- " << link_to_offset[k];
    if (link_to_offset[k] >= 0
        && link_to_offset[k] < static_cast<int>(_curve_offset->vertices().size())) {
      std::cout << ", " << link_to_offset[k] << ": "
                << _curve_offset->vertices()[link_to_offset[k]];
    }
    std::cout << std::endl;
  }
}

void Segment::printBaseOffsetPairs() {
  if (!requireOffsetCurve("printBaseOffsetPairs")) {
    logSkippingSegmentAction(
        "printBaseOffsetPairs", _name, "offset curve is not ready");
    return;
  }

    if (config.debug_level >= DebugLevel::join) PLOG(debug) << "base vertices -- base_link_to_offset_indices";

    if (config.debug_level >= DebugLevel::join) PLOG(debug) << "number of pairs: " + std::to_string(_base_offset_indices_pairs.size());

  for (auto i = 0; i < _base_offset_indices_pairs.size(); i++) {
    const BaseOffsetPair &pair = _base_offset_indices_pairs[i];
    std::string s = std::to_string(pair.base) + ": "
      + _curve_base->vertices()[pair.base]->printString()
      + " -- " + std::to_string(pair.offset) + ": "
      + _curve_offset->vertices()[pair.offset]->printString();

        if (config.debug_level >= DebugLevel::join) PLOG(debug) << s;
  }

}

int Segment::layupSide() {
  // Sign convention used throughout offset/build/buildAreas:
  // +1 = offset/build on the left of the directed base curve, -1 = right.
  return requireValidLayupSide("layupSide");
}

bool Segment::closed() const {
  return _curve_base != nullptr && _curve_base->isClosed();
}

PDCELVertex *Segment::getBeginVertex() {
  return _curve_base->vertices().front();
}

PDCELVertex *Segment::getEndVertex() { return _curve_base->vertices().back(); }

SVector3 Segment::getBeginTangent() {
  return SVector3(_curve_base->vertices()[0]->point(),
                  _curve_base->vertices()[1]->point());
}

SVector3 Segment::getEndTangent() {
  std::size_t n = _curve_base->vertices().size();
  return SVector3(_curve_base->vertices()[n - 2]->point(),
                  _curve_base->vertices()[n - 1]->point());
}

void Segment::addArea(PArea *area) { _areas.emplace_back(area); }

void Segment::setCurveOffset(Baseline *c) { _curve_offset.reset(c); }

void Segment::setPrevBoundVertices(std::vector<PDCELVertex *> vertices) {
  _prev_bound_vertices = vertices;
}

void Segment::setNextBoundVertices(std::vector<PDCELVertex *> vertices) {
  _next_bound_vertices = vertices;
}

std::size_t Segment::layerCount() const {
  if (!_layered_faces.empty()) {
    return _layered_faces.size();
  }
  std::size_t count = 0;
  for (const auto &area : _areas) {
    count += area->faces().size();
  }
  return count;
}

bool Segment::applyAdaptiveThicknessOffset(
    int side, bool &used_adaptive,
    prevabs::geo::LinearAdaptiveThicknessPlan &adaptive_plan) {
  used_adaptive = false;

  // Probe with a plain constant-thickness offset to see whether any base
  // region is too thin (skin dropped). If none, adopt the probe as the offset.
  std::vector<PDCELVertex *> probe_offset_vertices;
  BaseOffsetMap probe_pairs;
  std::vector<bool> probe_offset_resampled;
  std::vector<SPoint2> probe_pre_resample_raw_points;
  std::vector<int> probe_dropped_lo;
  std::vector<int> probe_dropped_hi;

  offset(_curve_base->vertices(), side, _layup->getTotalThickness(),
         probe_offset_vertices, probe_pairs,
         &probe_offset_resampled,
         &probe_pre_resample_raw_points,
         &probe_dropped_lo,
         &probe_dropped_hi);

  int repair_lo = -1;
  int repair_hi = -1;
  if (firstDroppedRange(
          probe_dropped_lo, probe_dropped_hi, &repair_lo, &repair_hi)) {
    adaptive_plan = makeAdaptiveThicknessPlan(
        _name, _curve_base->vertices(), _layup->getTotalThickness(),
        repair_lo, repair_hi);
    if (!adaptive_plan.ok) {
      PLOG(error) << "adaptive thickness: failed to build linear plan for "
                  << "segment '" << _name << "': "
                  << adaptive_plan.error;
      deleteUnregisteredVertices(probe_offset_vertices);
      return false;
    }

    prevabs::geo::VariableOffsetInput variable_input;
    variable_input.base = toPoint2List(_curve_base->vertices());
    variable_input.side = side;
    variable_input.tol = config.app.geo_tol;
    variable_input.half_thickness_by_base.reserve(
        adaptive_plan.stations.size());
    for (const auto &station : adaptive_plan.stations) {
      variable_input.half_thickness_by_base.push_back(
          station.half_thickness);
    }

    const auto variable_result =
        prevabs::geo::offsetVariableDistance(variable_input);
    if (!variable_result.ok) {
      PLOG(error) << "adaptive thickness: variable offset failed for "
                  << "segment '" << _name << "': "
                  << variable_result.error;
      deleteUnregisteredVertices(probe_offset_vertices);
      return false;
    }

    deleteUnregisteredVertices(probe_offset_vertices);
    assignVariableOffsetResult(
        variable_result, _curve_offset.get(), &_base_offset_indices_pairs,
        &_offset_vertex_resampled,
        &_offset_pre_resample_raw_points,
        &_dropped_base_ranges_lo,
        &_dropped_base_ranges_hi);
    used_adaptive = true;
    _adaptive_variable_offset = true;
    PLOG(info) << "adaptive thickness: segment '" << _name
               << "' uses linear variable offset over repair base["
               << adaptive_plan.range.repair_lo << ".."
               << adaptive_plan.range.repair_hi << "], taper base["
               << adaptive_plan.range.taper_lo << ".."
               << adaptive_plan.range.taper_hi << "], t="
               << adaptive_plan.range.design_half_thickness << " -> "
               << adaptive_plan.range.repaired_half_thickness;
  } else {
    // No thin region: adopt the probe result as the offset directly.
    _curve_offset->vertices() = probe_offset_vertices;
    _base_offset_indices_pairs = probe_pairs;
    _offset_vertex_resampled = probe_offset_resampled;
    _offset_pre_resample_raw_points = probe_pre_resample_raw_points;
    _dropped_base_ranges_lo = probe_dropped_lo;
    _dropped_base_ranges_hi = probe_dropped_hi;
  }
  return true;
}

void Segment::offsetCurveBase(bool enable_adaptive_thickness) {
  if (!requireBaseDefinition("offsetCurveBase")) {
    logSkippingSegmentAction(
        "offsetCurveBase", _name, "base definition is incomplete");
    return;
  }

  if (_state == LifecycleState::OffsetReady) {
    if (!validateStateInvariants("offsetCurveBase")) {
      logSkippingSegmentAction(
          "offsetCurveBase", _name,
          "existing offset-ready state violates invariants");
      return;
    }
    if (config.debug_level >= DebugLevel::join) PLOG(debug) << "offsetCurveBase: reusing existing offset curve for segment '"
                << _name << "'";
    return;
  }

  if (_state == LifecycleState::ShellBuilt ||
      _state == LifecycleState::AreasBuilt) {
    const std::string message =
        "Segment::offsetCurveBase cannot run after shell/areas build for segment '"
        + _name + "'";
    PLOG(error) << message;
    assert(false && "offsetCurveBase cannot run after build/buildAreas");
    return;
  }

  if (config.debug_level >= DebugLevel::join) PLOG(debug) << "offsetting the base curve of segment: " + _name;

  if (_curve_offset != nullptr) {
    PLOG(error) << "Segment::offsetCurveBase found stale offset state for segment '"
                << _name << "' while lifecycle state is BaseReady";
    deleteUnregisteredVertices(_curve_offset->vertices());
    _curve_offset.reset();
  }
  _base_offset_indices_pairs.clear();
  _offset_vertex_resampled.clear();
  _offset_pre_resample_raw_points.clear();
  _dropped_base_ranges_lo.clear();
  _dropped_base_ranges_hi.clear();
  _adaptive_variable_offset = false;

  const int side = requireValidLayupSide("offsetCurveBase");
  if (side == 0) {
    logSkippingSegmentAction(
        "offsetCurveBase", _name, "layup side is invalid");
    return;
  }

  // Build-path trace: this is the offset phase (root of the per-segment file;
  // the area phase appends to it later). See debug/segmentBuildDump.hpp.
  prevabs::debug::segmentTraceBegin(_name);
  prevabs::debug::SegmentTraceScope _trace_scope(
      "offsetCurveBase (" + std::string(closed() ? "closed" : "open")
      + ", side=" + std::to_string(side)
      + ", dist=" + std::to_string(_layup->getTotalThickness()) + ")");

  logClosedBaselineCuspIfAny(
      _curve_base, _name, _layup->getTotalThickness());

  _curve_offset.reset(new Baseline());
  bool used_adaptive_thickness = false;
  prevabs::geo::LinearAdaptiveThicknessPlan adaptive_plan;
  // Master switch off by default: the adaptive variable-offset path only runs
  // when the caller opts in AND the XML config targets this open segment.
  const bool may_use_adaptive_thickness =
      enable_adaptive_thickness
      && adaptiveThicknessTargetsSegment(_name) && !closed();

  if (may_use_adaptive_thickness) {
    prevabs::debug::segmentTracePush("adaptive-thickness variable offset path");
    if (!applyAdaptiveThicknessOffset(
            side, used_adaptive_thickness, adaptive_plan)) {
      prevabs::debug::segmentTracePush(
          "applyAdaptiveThicknessOffset FAILED -> no offset curve");
      _curve_offset.reset();
      return;
    }
  } else {
    if (enable_adaptive_thickness
        && adaptiveThicknessTargetsSegment(_name) && closed()) {
      PLOG(warning) << "adaptive thickness: segment '" << _name
                    << "' is closed; linear adaptive thickness currently "
                       "supports only open segments";
    }
    // Two-step offset: raw geometry first, then the base-offset map (which
    // applies the resample). See geo.hpp / offsetGeometry / buildBaseOffsetMap.
    //
    // Under the default layered-offset path keep the total-thickness shell RAW.
    // Per-layer curves are independently angle-bisector-resampled in
    // buildLayeredOffsetAreas; legacy keeps its base-vertex shell resample.
    const bool resample_shell = !useLayeredOffset();
    OffsetGeometry geom = offsetGeometry(
        _curve_base->vertices(), side, _layup->getTotalThickness());
    const int map_ok = buildBaseOffsetMap(
        _curve_base->vertices(), side, _layup->getTotalThickness(), geom,
        _curve_offset->vertices(), _base_offset_indices_pairs,
        &_offset_vertex_resampled,
        &_offset_pre_resample_raw_points,
        &_dropped_base_ranges_lo,
        &_dropped_base_ranges_hi,
        resample_shell);
    // Fail fast: an empty offset curve would be dereferenced downstream.
    if (!map_ok || _curve_offset->vertices().size() < 2) {
      throw std::runtime_error(
          "offsetCurveBase: failed to offset the base curve of segment '"
          + _name + "' (" + std::to_string(_curve_base->vertices().size())
          + " base vertices, total thickness "
          + std::to_string(_layup->getTotalThickness())
          + "); check that the segment baseline is not degenerate");
    }
  }
  _face = nullptr;
  _areas.clear();
  _head_vertex_offset = nullptr;
  _tail_vertex_offset = nullptr;
  _state = LifecycleState::OffsetReady;
  validateStateInvariants("offsetCurveBase");

  if (config.debug_level >= DebugLevel::join) PLOG(debug) << "base line: "
    << _curve_base->vertices().front()->printString() << " -> "
    << _curve_base->vertices().back()->printString();
  if (config.debug_level >= DebugLevel::join) PLOG(debug) << "offset line: "
    << _curve_offset->vertices().front()->printString() << " -> "
    << _curve_offset->vertices().back()->printString();

  // Phase-1 (plan-20260618-per-layer-offset-within-shell.md): the
  // base-offset-map debug dump moved to the end of `buildAreas`, where the
  // staircase is authoritatively re-derived from geometry. offsetCurveBase
  // no longer consumes the staircase. Stash the adaptive-thickness context
  // the relocated dump needs.
  _used_adaptive_thickness = used_adaptive_thickness;
  _adaptive_plan = adaptive_plan;
}

void Segment::build(const BuilderConfig &bcfg) {
  PLogContext segment_context("segment shell: " + _name);
  PLogSection segment_section(
      DebugLevel::join, "segment shell", _name);
  if (!requireExactState(LifecycleState::OffsetReady, "build")) {
    logSkippingSegmentAction(
        "build", _name, "segment is not in OffsetReady state");
    return;
  }
  if (!validateStateInvariants("build")) {
    logSkippingSegmentAction(
        "build", _name, "lifecycle invariants validation failed");
    return;
  }

  if (bcfg.debug_level >= DebugLevel::join) {
    if (bcfg.debug_level >= DebugLevel::join) PLOG(debug) << "building the overall shape of segment: " + _name;
    if (bcfg.debug_level >= DebugLevel::join) PLOG(debug) << "base line: "
    << _curve_base->vertices().front()->printString() << " -> "
    << _curve_base->vertices().back()->printString();
  }

  PDCELHalfEdge *he;

    if (bcfg.debug_level >= DebugLevel::join) PLOG(debug) << "creating half edges for the base curve";

  // Log the number of vertices of the base curve
    if (bcfg.debug_level >= DebugLevel::join) PLOG(debug) << "number of vertices of the base curve: " + std::to_string(_curve_base->vertices().size());

  for (auto i = 0; i < _curve_base->vertices().size() - 1; ++i) {

    // Debug log the two vertices i and i+1
        if (bcfg.debug_level >= DebugLevel::join) PLOG(debug) << "vertices: " + std::to_string(i) + " -- " + std::to_string(i + 1);

    he = bcfg.dcel->findHalfEdgeBetween(_curve_base->vertices()[i],
                                            _curve_base->vertices()[i + 1]);

    if (he == nullptr) {
      bcfg.dcel->addEdge(_curve_base->vertices()[i],
                               _curve_base->vertices()[i + 1]);
    }
  }

    if (bcfg.debug_level >= DebugLevel::join) PLOG(debug) << "creating half edges for the offset curve";
  for (int i = 0; i < _curve_offset->vertices().size() - 1; ++i) {
    bcfg.dcel->addEdge(_curve_offset->vertices()[i],
                             _curve_offset->vertices()[i + 1]);
  }

  // Closed segment: build a true annulus (base ring + offset ring stay as two
  // separate closed loops). No slit connecting them — the material region is
  // the face between the outer and inner loops. See buildClosedShell.
  if (closed()) {
    buildClosedShell(bcfg);
    return;
  }

  // Create half edge loop and face
    if (bcfg.debug_level >= DebugLevel::join) PLOG(debug) << "creating the half edge loop and face";
  PDCELHalfEdgeLoop *hel;
  he = bcfg.dcel->findHalfEdgeBetween(_curve_base->vertices()[0],
                                          _curve_base->vertices()[1]);
  if (he == nullptr) {
    logMissingHalfEdgeBetween(
        "build", _name, _curve_base->vertices()[0],
        _curve_base->vertices()[1], bcfg);
    return;
  }
  if (requireValidLayupSide("build") < 0) {
    he = he->twin();
  }
  hel = bcfg.dcel->addHalfEdgeLoop(he);
  // Fail fast: a discarded (open) loop cannot become the shell face.
  if (hel == nullptr) {
    throw std::runtime_error(
        "Segment::build: shell boundary of segment '" + _name
        + "' is not a closed half-edge loop; the joints at its ends likely "
          "produced inconsistent offset edges (e.g. a segment shorter than "
          "the joint reach at a sharp corner)");
  }

  _face = bcfg.dcel->addFace(hel);
  bcfg.model->setFaceName(_face, _name + "_face");

  bcfg.dcel->setLoopKept(hel, true);
  hel->setFace(_face);
  _state = LifecycleState::ShellBuilt;
  validateStateInvariants("build");

  const std::size_t loop_steps = countLoopSteps(hel->incidentEdge());
  const std::size_t nominal_loop_steps =
      _curve_base->vertices().size() + _curve_offset->vertices().size();
  const std::size_t warn_loop_steps =
      std::max<std::size_t>(nominal_loop_steps * 3, nominal_loop_steps + 12);
  if (loop_steps > warn_loop_steps) {
    PLOG(warning) << "segment shell loop walked more steps than expected"
                  << " for segment '" << _name << "': "
                  << loop_steps << " steps vs expected <= "
                  << warn_loop_steps;
  }
  PLOG(info) << "built segment " << _name
             << ": " << _curve_base->vertices().size() << " base verts, "
             << _curve_offset->vertices().size() << " offset verts, "
             << "loop walked " << loop_steps << " steps";
  segment_section.setEndDetails(
      "base_verts=" + std::to_string(_curve_base->vertices().size())
      + ", offset_verts=" + std::to_string(_curve_offset->vertices().size())
      + ", loop_steps=" + std::to_string(loop_steps));
}

void Segment::buildClosedShell(const BuilderConfig &bcfg) {
  PDCEL *dcel = bcfg.dcel;
  const std::vector<PDCELVertex *> &base_v = _curve_base->vertices();
  const std::vector<PDCELVertex *> &off_v = _curve_offset->vertices();

  // Signed area of a closed ring in the (y, z) plane (drops a trailing
  // duplicate closer). The magnitude decides which ring encloses the other;
  // the sign is not relied on — direction() classifies the built loops.
  auto ringArea = [](const std::vector<PDCELVertex *> &v) {
    const std::size_t n =
        (v.size() >= 2 && v.front() == v.back()) ? v.size() - 1 : v.size();
    double a = 0.0;
    for (std::size_t k = 0; k < n; ++k) {
      const PDCELVertex *p = v[k];
      const PDCELVertex *q = v[(k + 1) % n];
      a += p->y() * q->z() - q->y() * p->z();
    }
    return 0.5 * a;
  };

  // The larger ring is the annulus outer boundary; the smaller is the hole.
  // This holds whether the layup sits inside the base (offset smaller) or
  // outside it (offset larger) — so base is NOT assumed to be the outer ring.
  const bool base_is_outer =
      std::fabs(ringArea(base_v)) >= std::fabs(ringArea(off_v));
  const std::vector<PDCELVertex *> &outer_v = base_is_outer ? base_v : off_v;
  const std::vector<PDCELVertex *> &inner_v = base_is_outer ? off_v : base_v;

  // For each ring build both half-edge loops and keep the one carrying the
  // material on its interior (left) side: the outer boundary walked CCW
  // (direction +1), the inner hole walked CW (direction -1). direction()
  // classifies geometrically, so no winding assumption is needed. The dropped
  // loop (exterior of the outer ring / central void of the inner ring) is
  // released back to the temp-loop pass, exactly like the open shell's twins.
  auto pickLoop = [&](const std::vector<PDCELVertex *> &v, int want_dir,
                      PDCELHalfEdgeLoop *&keep) -> bool {
    PDCELHalfEdge *he = dcel->findHalfEdgeBetween(v[0], v[1]);
    if (he == nullptr) return false;
    PDCELHalfEdgeLoop *la = dcel->addHalfEdgeLoop(he);
    PDCELHalfEdgeLoop *lb = dcel->addHalfEdgeLoop(he->twin());
    if (la == nullptr || lb == nullptr) return false;
    PDCELHalfEdgeLoop *good = (la->direction() == want_dir) ? la : lb;
    PDCELHalfEdgeLoop *drop = (good == la) ? lb : la;
    dcel->removeHalfEdgeLoop(drop);
    keep = good;
    return true;
  };

  PDCELHalfEdgeLoop *outer_loop = nullptr;
  PDCELHalfEdgeLoop *inner_loop = nullptr;
  if (!pickLoop(outer_v, 1, outer_loop)
      || !pickLoop(inner_v, -1, inner_loop)) {
    logMissingHalfEdgeBetween(
        "buildClosedShell", _name, outer_v[0], outer_v[1], bcfg);
    return;
  }

  // Outer loop → the material face; inner loop → its hole. Both loops are kept
  // so the post-build temp-loop pass preserves the annulus.
  _face = dcel->addFace(outer_loop);
  bcfg.model->setFaceName(_face, _name + "_face");
  outer_loop->setFace(_face);
  dcel->setLoopKept(outer_loop, true);

  _face->addInnerComponent(inner_loop->incidentEdge());
  inner_loop->setFace(_face);
  dcel->setLoopKept(inner_loop, true);
  PDCELFace *f = _face;
  walkLoopWithLimit(inner_loop->incidentEdge(),
                    [f](PDCELHalfEdge *he) { he->setIncidentFace(f); });

  _state = LifecycleState::ShellBuilt;
  validateStateInvariants("buildClosedShell");

  PLOG(info) << "built closed annulus segment " << _name << ": "
             << base_v.size() << " base verts, " << off_v.size()
             << " offset verts (outer=" << (base_is_outer ? "base" : "offset")
             << ")";
}
