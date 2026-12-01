// Pure-logic Stage C reverse-match bridge for plan-20260514-
// clipper2-offset-backend.md §5.
//
// This translation unit deliberately has **no PDCELVertex / spdlog /
// geo.hpp dependency** so it can be linked into standalone unit
// tests (test_offset_clipper2) alongside Stage B's offset_clipper2.cpp.
// The PDCELVertex adapter that consumes a ReverseMatchPlan and
// materialises PDCELVertex* objects lives in
// `offset_clipper2_pdcel.cpp` and pulls in the heavier headers.

#include "offset_clipper2.hpp"
#include "globalConstants.hpp"  // GEO_COINCIDENCE_TOL (declarations only; no heavy deps)

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <limits>
#include <string>
#include <utility>

using namespace dcel;  // phase 0: DCEL types moved to namespace dcel

namespace prevabs {
namespace geo {

namespace {

// ---------------------------------------------------------------------------
// Local staircase validator — duplicates the body of
// src/geo/offset.cpp's `validateBaseOffsetMap` but stays in this TU so
// the pure-logic layer does not have to include geo.hpp (which would
// drag in PDCELVertex, Material, etc.). The single source of truth
// for the invariant is still `include/geo_types.hpp:27`.
// ---------------------------------------------------------------------------

bool staircaseValid(const BaseOffsetMap& m, std::string* err) {
  for (std::size_t i = 0; i < m.size(); ++i) {
    if (m[i].base < 0 || m[i].offset < 0) {
      if (err) *err = "negative index at pair " + std::to_string(i);
      return false;
    }
    if (i == 0) continue;
    const int db = m[i].base   - m[i - 1].base;
    const int dd = m[i].offset - m[i - 1].offset;
    if (db < 0 || dd < 0 || db > 1 || dd > 1) {
      if (err) {
        *err = "staircase violation between pairs "
               + std::to_string(i - 1) + " and " + std::to_string(i);
      }
      return false;
    }
  }
  return true;
}

// ---------------------------------------------------------------------------
// §5.1  pickPrimary — choose the largest-absolute-area polygon.
// ---------------------------------------------------------------------------

double signedArea(const std::vector<SPoint2>& p) {
  if (p.size() < 3) return 0.0;
  double a = 0.0;
  const std::size_t n = p.size();
  for (std::size_t i = 0; i < n; ++i) {
    const auto& p0 = p[i];
    const auto& p1 = p[(i + 1) % n];
    a += p0.x() * p1.y() - p1.x() * p0.y();
  }
  return 0.5 * a;
}

SPoint2 polygonCentroid(const std::vector<SPoint2>& p) {
  if (p.empty()) return SPoint2(0.0, 0.0);
  double sx = 0.0;
  double sy = 0.0;
  for (const auto& q : p) {
    sx += q.x();
    sy += q.y();
  }
  return SPoint2(sx / static_cast<double>(p.size()),
                 sy / static_cast<double>(p.size()));
}

SPoint2 bboxCentroid(const std::vector<SPoint2>& p) {
  if (p.empty()) return SPoint2(0.0, 0.0);
  double xmin = p[0].x(), xmax = p[0].x();
  double ymin = p[0].y(), ymax = p[0].y();
  for (const auto& q : p) {
    if (q.x() < xmin) xmin = q.x();
    if (q.x() > xmax) xmax = q.x();
    if (q.y() < ymin) ymin = q.y();
    if (q.y() > ymax) ymax = q.y();
  }
  return SPoint2(0.5 * (xmin + xmax), 0.5 * (ymin + ymax));
}

// pickPrimaryOpen: choose the open OffsetPolygon whose attributed
// `base_seg` indices span the widest range (max - min). Area is not a
// meaningful selector for one-sided open polylines (they have ~zero
// signed area), but base_seg span directly measures "how much of the
// base this run actually covers" — exactly the property we want when
// the open Butt-wrap filter has produced multiple disconnected runs
// from pathological inputs (very high curvature, large dist/length).
//
// Returns -1 when no candidate has >= 2 points or no attributed source.
int pickPrimaryOpen(const std::vector<OffsetPolygon>& polys,
                    const std::vector<SPoint2>&       base) {
  (void)base;
  int leader = -1;
  int leader_span = -1;
  for (int i = 0; i < static_cast<int>(polys.size()); ++i) {
    if (polys[i].points.size() < 2) continue;
    int lo = std::numeric_limits<int>::max();
    int hi = std::numeric_limits<int>::min();
    for (const auto& s : polys[i].sources) {
      if (s.base_seg >= 0) {
        if (s.base_seg < lo) lo = s.base_seg;
        if (s.base_seg > hi) hi = s.base_seg;
      }
    }
    if (lo > hi) continue;
    const int span = hi - lo;
    if (span > leader_span) {
      leader_span = span;
      leader = i;
    }
  }
  return leader;
}

// Stage F pickPrimary: largest |signed area|; on near-ties (within
// 5% of the best), break the tie by polygon centroid distance to the
// base bbox centroid (plan-20260514 §5.1 priority 2).
int pickPrimary(const std::vector<OffsetPolygon>& polys,
                const std::vector<SPoint2>&       base) {
  // Pass 1: largest |signed area|.
  int    leader = -1;
  double leader_area = -1.0;
  for (int i = 0; i < static_cast<int>(polys.size()); ++i) {
    if (polys[i].points.size() < 3) continue;
    const double a = std::fabs(signedArea(polys[i].points));
    if (a > leader_area) {
      leader_area = a;
      leader = i;
    }
  }
  if (leader < 0) return -1;

  // Pass 2: tie-break candidates within 5% of leader.
  constexpr double kTieFactor = 0.95;
  const double tie_threshold = leader_area * kTieFactor;
  int    n_close = 0;
  for (int i = 0; i < static_cast<int>(polys.size()); ++i) {
    if (polys[i].points.size() < 3) continue;
    if (std::fabs(signedArea(polys[i].points)) >= tie_threshold) {
      ++n_close;
    }
  }
  if (n_close <= 1) return leader;

  // Multiple candidates: prefer the one whose vertex-mean centroid is
  // closest to the base bbox centroid.
  const SPoint2 base_c = bboxCentroid(base);
  int    best = leader;
  double best_d2 = INFINITY;
  for (int i = 0; i < static_cast<int>(polys.size()); ++i) {
    if (polys[i].points.size() < 3) continue;
    if (std::fabs(signedArea(polys[i].points)) < tie_threshold) continue;
    const SPoint2 c = polygonCentroid(polys[i].points);
    const double dx = c.x() - base_c.x();
    const double dy = c.y() - base_c.y();
    const double d2 = dx * dx + dy * dy;
    if (d2 < best_d2) {
      best_d2 = d2;
      best = i;
    }
  }
  return best;
}

// ---------------------------------------------------------------------------
// §5.2  Per-vertex base attribution.
// ---------------------------------------------------------------------------

int attributeOne(const OffsetVertexSource& src,
                 int n_base_distinct,
                 bool closed) {
  if (src.base_seg < 0) return -1;
  int b = src.base_seg + (src.base_u > 0.5 ? 1 : 0);
  if (closed) {
    if (n_base_distinct <= 0) return -1;
    b = ((b % n_base_distinct) + n_base_distinct) % n_base_distinct;
  } else {
    if (b < 0) b = 0;
    if (b > n_base_distinct - 1) b = n_base_distinct - 1;
  }
  return b;
}

// Two-pass fill of -1 entries — forward sweep carries the last valid
// value forward, then a backward sweep catches leading gaps.
void forwardFill(std::vector<int>& cand) {
  const int n = static_cast<int>(cand.size());
  if (n == 0) return;
  int seed_val = -1;
  for (int v : cand) if (v >= 0) { seed_val = v; break; }
  if (seed_val < 0) return;

  int last = -1;
  for (int i = 0; i < n; ++i) {
    if (cand[i] >= 0) last = cand[i];
    else if (last >= 0) cand[i] = last;
  }
  int next = -1;
  for (int i = n - 1; i >= 0; --i) {
    if (cand[i] >= 0) next = cand[i];
    else if (next >= 0) cand[i] = next;
  }
}

// ---------------------------------------------------------------------------
// §5.3.1  Rotation — for closed inputs, rotate so the offset vertex
// at position 0 sits at the start of the lowest-cand_base run.
// ---------------------------------------------------------------------------

int findRotationStart(const std::vector<int>& cand) {
  const int n = static_cast<int>(cand.size());
  if (n == 0) return 0;
  int min_val = cand[0];
  for (int v : cand) if (v < min_val) min_val = v;
  for (int i = 0; i < n; ++i) {
    if (cand[i] == min_val) {
      const int prev = cand[(i - 1 + n) % n];
      if (prev != min_val) return i;
    }
  }
  return 0;
}

template <typename T>
void rotateInPlace(std::vector<T>& v, int k_start) {
  if (k_start <= 0) return;
  std::rotate(v.begin(), v.begin() + k_start, v.end());
}

// ---------------------------------------------------------------------------
// §5.3.2 / §5.3.3  Unroll cand_base[] into non-decreasing walked_base[].
// ---------------------------------------------------------------------------

std::vector<int> unrollMonotone(const std::vector<int>& cand,
                                int n_base_distinct,
                                bool closed) {
  const int m = static_cast<int>(cand.size());
  std::vector<int> walked(m, 0);
  if (m == 0) return walked;
  walked[0] = cand[0];
  for (int k = 1; k < m; ++k) {
    const int prev = walked[k - 1];
    const int raw  = cand[k];
    if (closed) {
      const int prev_mod = ((prev % n_base_distinct) + n_base_distinct)
                           % n_base_distinct;
      const int step = ((raw - prev_mod) % n_base_distinct
                        + n_base_distinct) % n_base_distinct;
      walked[k] = prev + step;
    } else {
      walked[k] = std::max(prev, raw);
    }
  }
  return walked;
}

// ---------------------------------------------------------------------------
// §5.3 / §5.4  Build id_pairs from walked_base, record dropped ranges.
// ---------------------------------------------------------------------------

void emit(BaseOffsetMap& m, int b, int o) { m.emplace_back(b, o); }

void buildIdPairs(const std::vector<int>& walked,
                  int n_base_distinct,
                  bool closed,
                  BaseOffsetMap& id_pairs,
                  std::vector<int>& dropped_lo,
                  std::vector<int>& dropped_hi) {
  const int m = static_cast<int>(walked.size());
  if (m == 0) return;

  emit(id_pairs, walked[0], 0);
  for (int k = 1; k < m; ++k) {
    const int prev_b = walked[k - 1];
    const int cur_b  = walked[k];
    if (cur_b == prev_b) {
      emit(id_pairs, cur_b, k);
    } else if (cur_b == prev_b + 1) {
      emit(id_pairs, cur_b, k);
    } else {
      for (int b = prev_b + 1; b < cur_b; ++b) {
        emit(id_pairs, b, k - 1);
      }
      emit(id_pairs, cur_b, k);
      dropped_lo.push_back(prev_b + 1);
      dropped_hi.push_back(cur_b - 1);
    }
  }

  // Tail forward-fill: if `walked.back()` doesn't reach the last
  // distinct base index, extend the staircase by repeating offset
  // index m-1. Applies to BOTH closed and open inputs — open paths
  // need it when the filtered run anchor doesn't reach base[N-1]
  // (typically only on pathological inputs).
  {
    const int last_b = walked.back();
    for (int b = last_b + 1; b < n_base_distinct; ++b) {
      emit(id_pairs, b, m - 1);
    }
    if (last_b < n_base_distinct - 1) {
      dropped_lo.push_back(last_b + 1);
      dropped_hi.push_back(n_base_distinct - 1);
    }
  }

  if (closed) {
    // Wrap pair (N_distinct, M_off_raw) — closed-only. Lets the
    // PDCELVertex adapter wire the trailing-duplicate cleanly.
    emit(id_pairs, n_base_distinct, m);
  }
}

// Force id_pairs to start at base index 0. Prepends (0,0)..(b0-1,0)
// and records the prepended range as dropped. Applies to both closed
// and open inputs (the open filtered run anchor may not coincide with
// base[0] on pathological inputs).
void anchorAtZero(BaseOffsetMap& id_pairs,
                  std::vector<int>& dropped_lo,
                  std::vector<int>& dropped_hi) {
  if (id_pairs.empty()) return;
  const int b0 = id_pairs.front().base;
  if (b0 == 0) return;
  BaseOffsetMap prepend;
  prepend.reserve(b0);
  for (int b = 0; b < b0; ++b) prepend.emplace_back(b, 0);
  dropped_lo.push_back(0);
  dropped_hi.push_back(b0 - 1);
  id_pairs.insert(id_pairs.begin(), prepend.begin(), prepend.end());
}

// ---------------------------------------------------------------------------
// Re-anchor interior dropped-range base vertices to their nearest bounding
// offset vertex (OPEN inputs only).
//
// buildIdPairs forward-fills every base index inside a dropped gap to the
// offset point *before* the gap (k-1). At a thin TE / pinch the far side of
// the collapsed arc sits much closer to the offset point *after* the gap
// (k); anchoring it to k-1 makes the area ribs fan back across the section
// and self-intersect (gmsh "Unable to recover the edge"). For each interior
// gap [lo,hi] bounded by offset o_before (pair at base lo-1) and o_after
// (pair at base hi+1), o_after == o_before + 1, so we may switch the
// assignment from o_before to o_after at the first base vertex that is
// geometrically closer to o_after, keeping it monotone — the staircase stays
// valid (each step changes base/offset by at most 1).
void reanchorDroppedRanges(BaseOffsetMap& id_pairs,
                           const std::vector<int>& dropped_lo,
                           const std::vector<int>& dropped_hi,
                           const std::vector<SPoint2>& base_pts,
                           const std::vector<SPoint2>& offset_pts) {
  if (id_pairs.empty()) return;
  auto dist2 = [](const SPoint2& a, const SPoint2& b) {
    const double dx = a.x() - b.x(), dy = a.y() - b.y();
    return dx * dx + dy * dy;
  };
  const int n_base   = static_cast<int>(base_pts.size());
  const int n_offset = static_cast<int>(offset_pts.size());
  for (std::size_t r = 0; r < dropped_lo.size(); ++r) {
    const int lo = dropped_lo[r];
    const int hi = dropped_hi[r];
    // Skip leading (anchorAtZero) and tail forward-fill drops — they have
    // only one bounding offset, so there is nothing nearer to switch to.
    if (lo <= 0 || hi >= n_base - 1) continue;
    // Bounding offsets: last pair at base lo-1 (highest offset there) and
    // first pair at base hi+1 (lowest offset there) flank the gap.
    int o_before = -1, o_after = -1;
    for (const auto& p : id_pairs) {
      if (p.base == lo - 1) o_before = p.offset;
      if (p.base == hi + 1 && o_after < 0) o_after = p.offset;
    }
    if (o_before < 0 || o_after != o_before + 1) continue;
    if (o_after >= n_offset) continue;
    bool switched = false;
    for (auto& p : id_pairs) {
      if (p.base < lo || p.base > hi) continue;
      if (p.base >= n_base) continue;
      if (!switched
          && dist2(base_pts[p.base], offset_pts[o_after])
               < dist2(base_pts[p.base], offset_pts[o_before])) {
        switched = true;
      }
      p.offset = switched ? o_after : o_before;
    }
  }
}

}  // namespace


// ===========================================================================
// collapseCoincidentOffsetSteps — drop zero-length offset edges.
//
// At a sharp concave cusp Clipper2 (precision=8) can emit two coincident
// offset vertices for a single base vertex: a "vertical" staircase step
// (same base index, offset index advances by 1) whose two offset points
// are geometrically identical. `staircaseValid` accepts it (the index
// step is monotone) but downstream `createIntermediateAreas` turns it
// into a zero-width area with a zero-length base edge, which corrupts the
// DCEL half-edge linkage and sends `walkLoopWithLimit` into a runaway
// allocation (std::bad_alloc). Removing the duplicate offset vertex is
// geometrically lossless (a zero-length edge carries no shape) and
// restores the 1:1 base↔offset count so the layered-offset path no longer
// falls back to the fragile legacy builder.
//
// Also applies to CLOSED inputs: a coincident pair left in a closed shell
// is merged into one DCEL vertex on insertion, leaving a self-loop edge
// that corrupts the closed layer carve. The closed (N, M) wrap pair is
// re-indexed through remap[n_off].
// ===========================================================================
void collapseCoincidentOffsetSteps(ReverseMatchPlan& m) {
  if (m.offset_points.size() < 2 || m.id_pairs.size() < 2) return;

  // Coincidence threshold: comfortably above the Clipper2 precision=8
  // grid (1e-8) yet orders of magnitude below any real offset/edge
  // feature size, so only genuine zero-length steps are folded.
  const double tol2 = GEO_COINCIDENCE_TOL * GEO_COINCIDENCE_TOL;

  const int n_off = static_cast<int>(m.offset_points.size());
  std::vector<bool> drop(n_off, false);
  for (std::size_t i = 1; i < m.id_pairs.size(); ++i) {
    // Any step that advances the offset (vertical or diagonal) may land on a
    // coincident vertex; folding it leaves a valid (horizontal) step.
    const int dd = m.id_pairs[i].offset - m.id_pairs[i - 1].offset;
    if (dd != 1) continue;
    const int j = m.id_pairs[i].offset;
    if (j < 1 || j >= n_off) continue;
    const double dx = m.offset_points[j].x() - m.offset_points[j - 1].x();
    const double dy = m.offset_points[j].y() - m.offset_points[j - 1].y();
    if (dx * dx + dy * dy <= tol2) drop[j] = true;
  }

  bool any = false;
  for (bool b : drop) if (b) { any = true; break; }
  if (!any) return;

  // old offset index -> new offset index (dropped ones fold onto their
  // surviving predecessor).
  // +1: a closed plan ends with the wrap pair (N, n_off).
  std::vector<int> remap(n_off + 1, 0);
  std::vector<SPoint2> new_pts;
  std::vector<bool> new_res;
  const bool have_res = m.offset_resampled.size() == m.offset_points.size();
  int next = 0;
  for (int j = 0; j < n_off; ++j) {
    if (drop[j]) {
      remap[j] = (next > 0) ? next - 1 : 0;
    } else {
      remap[j] = next++;
      new_pts.push_back(m.offset_points[j]);
      if (have_res) new_res.push_back(m.offset_resampled[j]);
    }
  }
  remap[n_off] = next;

  // Re-index id_pairs; a folded pair becomes an exact duplicate of its
  // predecessor and is dropped to keep the staircase strictly stepping.
  BaseOffsetMap new_pairs;
  new_pairs.reserve(m.id_pairs.size());
  for (std::size_t i = 0; i < m.id_pairs.size(); ++i) {
    const BaseOffsetPair p(m.id_pairs[i].base, remap[m.id_pairs[i].offset]);
    if (!new_pairs.empty() && new_pairs.back().base == p.base
        && new_pairs.back().offset == p.offset) {
      continue;
    }
    new_pairs.push_back(p);
  }

  m.offset_points    = std::move(new_pts);
  if (have_res) m.offset_resampled = std::move(new_res);
  m.id_pairs         = std::move(new_pairs);
}


ReverseMatchPlan planReverseMatch(
    const std::vector<SPoint2>&        base,
    bool                               base_is_closed,
    int                                side,
    double                             dist,
    const std::vector<OffsetPolygon>&  polygons) {
  (void)side;
  (void)dist;

  ReverseMatchPlan out;
  out.closed = base_is_closed;

  if (base.size() < 2 || polygons.empty()) return out;

  // Primary picking dispatches on closed/open. Closed inputs select by
  // |signed area| (with centroid tie-break); open inputs select by
  // base_seg span (area ≈ 0 for one-sided open polylines).
  const int primary_idx = base_is_closed
                            ? pickPrimary(polygons, base)
                            : pickPrimaryOpen(polygons, base);
  if (primary_idx < 0) return out;
  const OffsetPolygon& primary = polygons[primary_idx];
  const std::size_t min_pts = base_is_closed ? 3u : 2u;
  if (primary.points.size() < min_pts) return out;

  // Stage F multi-branch diagnostics — closed only. For open inputs
  // the polygon area is ~0 so areas would carry no signal; the open
  // counterpart "how many runs were dropped" is implicitly visible via
  // `polygons.size() - 1` to the caller.
  if (base_is_closed) {
    out.primary_polygon_area = std::fabs(signedArea(primary.points));
    if (polygons.size() > 1) {
      std::vector<double> dropped;
      dropped.reserve(polygons.size() - 1);
      for (int i = 0; i < static_cast<int>(polygons.size()); ++i) {
        if (i == primary_idx) continue;
        dropped.push_back(std::fabs(signedArea(polygons[i].points)));
      }
      std::sort(dropped.begin(), dropped.end(), std::greater<double>());
      out.dropped_polygon_areas = std::move(dropped);
    }
  }

  const int n_base_distinct = static_cast<int>(base.size());

  std::vector<int> cand(primary.points.size(), -1);
  for (std::size_t k = 0; k < primary.points.size(); ++k) {
    cand[k] = attributeOne(primary.sources[k], n_base_distinct,
                           base_is_closed);
  }
  forwardFill(cand);

  bool any_valid = false;
  for (int v : cand) if (v >= 0) { any_valid = true; break; }
  if (!any_valid) return out;

  std::vector<SPoint2> points_rot = primary.points;
  // Mirror the points array with the per-vertex origin tag. Length-
  // pad with `false` if upstream forgot to populate it (defensive —
  // a missing tag is conservatively reported as "raw Clipper2").
  std::vector<bool> resampled_rot = primary.resampled;
  if (resampled_rot.size() != points_rot.size()) {
    resampled_rot.assign(points_rot.size(), false);
  }
  if (base_is_closed) {
    // Rotation only makes sense on a cyclic walk. For open inputs the
    // Phase 1 extractor already orients the run from P_0 toward
    // P_{N-1} (base_seg non-decreasing).
    const int k_start = findRotationStart(cand);
    rotateInPlace(cand,          k_start);
    rotateInPlace(points_rot,    k_start);
    rotateInPlace(resampled_rot, k_start);
  }

  const std::vector<int> walked =
      unrollMonotone(cand, n_base_distinct, base_is_closed);

  buildIdPairs(walked, n_base_distinct, base_is_closed,
               out.id_pairs,
               out.dropped_base_ranges_lo,
               out.dropped_base_ranges_hi);

  // Anchor the staircase at base index 0 if the first attributed index
  // wasn't already 0 (prepends forward-fill pairs). Applies to both
  // closed and open inputs.
  anchorAtZero(out.id_pairs, out.dropped_base_ranges_lo,
               out.dropped_base_ranges_hi);

  // Re-anchor interior dropped-range base vertices to their nearest bounding
  // offset vertex so thin-TE pinch ribs don't fan back and self-intersect.
  // OPEN only — closed base indexing wraps (modular) and ends with the
  // (N_distinct, M) wrap pair, which the linear re-anchor doesn't model.
  if (!base_is_closed) {
    reanchorDroppedRanges(out.id_pairs,
                          out.dropped_base_ranges_lo,
                          out.dropped_base_ranges_hi,
                          base, points_rot);
  }

  out.offset_points    = std::move(points_rot);
  out.offset_resampled = std::move(resampled_rot);
  // Debug overlay: carry the pre-resample raw vertex snapshot through.
  // No rotation — it is rendered as an unordered scatter.
  out.pre_resample_raw_points = primary.pre_resample_points;

  std::string err;
  if (!staircaseValid(out.id_pairs, &err)) return out;

  out.ok = true;
  return out;
}

// ===========================================================================
// planReverseMatchByNearest — alternative point-to-point pairing.
// See header for the algorithm description.
// ===========================================================================

namespace {

inline double distSq(const SPoint2& a, const SPoint2& b) {
  const double dx = a.x() - b.x();
  const double dy = a.y() - b.y();
  return dx * dx + dy * dy;
}

// Foot-of-perpendicular distance from query point `q` to the base
// polyline. Mirrors `attributeSource`'s acceptance gate (1.5 * dist)
// without depending on the offset_clipper2.cpp TU.
double footDistToBase(const SPoint2& q,
                      const std::vector<SPoint2>& base,
                      bool closed) {
  const int n_v = static_cast<int>(base.size());
  if (n_v < 2) return std::numeric_limits<double>::infinity();
  const int n_s = closed ? n_v : (n_v - 1);
  double best = std::numeric_limits<double>::infinity();
  for (int i = 0; i < n_s; ++i) {
    const int j  = (closed && i == n_v - 1) ? 0 : i + 1;
    const auto& a = base[i];
    const auto& b = base[j];
    const double dx = b.x() - a.x();
    const double dy = b.y() - a.y();
    const double len2 = dx * dx + dy * dy;
    double u;
    if (len2 == 0.0) {
      u = 0.0;
    } else {
      u = ((q.x() - a.x()) * dx + (q.y() - a.y()) * dy) / len2;
      if (u < 0.0) u = 0.0;
      if (u > 1.0) u = 1.0;
    }
    const double fx  = a.x() + u * dx;
    const double fy  = a.y() + u * dy;
    const double rdx = q.x() - fx;
    const double rdy = q.y() - fy;
    const double d   = std::sqrt(rdx * rdx + rdy * rdy);
    if (d < best) best = d;
  }
  return best;
}

}  // namespace

ReverseMatchPlan planReverseMatchByNearest(
    const std::vector<SPoint2>&        base,
    bool                               base_is_closed,
    int                                side,
    double                             dist,
    const std::vector<OffsetPolygon>&  polygons) {
  (void)side;

  ReverseMatchPlan out;
  out.closed = base_is_closed;

  if (base.size() < 2 || polygons.empty() || !(dist > 0.0)) return out;

  const int primary_idx = base_is_closed
                            ? pickPrimary(polygons, base)
                            : pickPrimaryOpen(polygons, base);
  if (primary_idx < 0) return out;
  const OffsetPolygon& primary = polygons[primary_idx];

  // Prefer the pre-resample raw vertex sequence when available — that
  // is the whole point of this variant. Falls back to `points` for
  // closed inputs (which never resample) and for open runs that
  // didn't trigger resample.
  const std::vector<SPoint2>& src_seq =
      primary.pre_resample_points.empty() ? primary.points
                                          : primary.pre_resample_points;

  const int M = static_cast<int>(src_seq.size());
  const int min_pts = base_is_closed ? 3 : 2;
  if (M < min_pts) return out;

  // Stage F multi-branch diagnostics — closed only, mirrors planReverseMatch.
  if (base_is_closed) {
    out.primary_polygon_area = std::fabs(signedArea(primary.points));
    if (polygons.size() > 1) {
      std::vector<double> dropped;
      dropped.reserve(polygons.size() - 1);
      for (int i = 0; i < static_cast<int>(polygons.size()); ++i) {
        if (i == primary_idx) continue;
        dropped.push_back(std::fabs(signedArea(polygons[i].points)));
      }
      std::sort(dropped.begin(), dropped.end(), std::greater<double>());
      out.dropped_polygon_areas = std::move(dropped);
    }
  }

  // ---------------------------------------------------------------------
  // Step 1: per-offset validity (foot-of-perpendicular gate).
  // ---------------------------------------------------------------------
  const double radius = 1.5 * dist;
  std::vector<bool> src_valid(M, true);
  int n_valid = 0;
  for (int m = 0; m < M; ++m) {
    if (footDistToBase(src_seq[m], base, base_is_closed) > radius) {
      src_valid[m] = false;
    } else {
      ++n_valid;
    }
  }
  if (n_valid == 0) return out;

  // ---------------------------------------------------------------------
  // Step 2: seed. `j_seed` is the offset index (in src_seq's original
  // numbering) whose point is closest to base[0].
  // ---------------------------------------------------------------------
  int    j_seed = -1;
  double d_seed = std::numeric_limits<double>::infinity();
  for (int m = 0; m < M; ++m) {
    if (!src_valid[m]) continue;
    const double d = distSq(base[0], src_seq[m]);
    if (d < d_seed) { d_seed = d; j_seed = m; }
  }
  if (j_seed < 0) return out;

  // ---------------------------------------------------------------------
  // Step 3: rotate for closed inputs so off[0] == src_seq[j_seed].
  // For open inputs leave the polyline as-is; the seed is in src_seq's
  // native frame.
  // ---------------------------------------------------------------------
  std::vector<SPoint2> off(M);
  std::vector<bool>    off_valid(M);
  if (base_is_closed) {
    for (int m = 0; m < M; ++m) {
      const int src_m = (j_seed + m) % M;
      off[m]       = src_seq[src_m];
      off_valid[m] = src_valid[src_m];
    }
  } else {
    off       = src_seq;
    off_valid = src_valid;
  }
  const int j_seed_rot = base_is_closed ? 0 : j_seed;

  // ---------------------------------------------------------------------
  // Step 4: forward pass. For each base[i], walk j forward (unrolled
  // for closed) starting from the previous pairing. Stop when the
  // point-to-point distance starts increasing. Pair base[i] with
  // the j of minimum distance.
  // ---------------------------------------------------------------------
  const int N = static_cast<int>(base.size());
  std::vector<int> pair_for_base(N, 0);  // unrolled offset index per base
  pair_for_base[0] = j_seed_rot;

  for (int i = 1; i < N; ++i) {
    const int j_last = pair_for_base[i - 1];
    int    j_min = j_last;
    double d_min = distSq(base[i], off[j_last % M]);

    // For closed we may walk up to a full revolution; for open we
    // stop at the polyline end.
    const int j_limit = base_is_closed ? (j_last + M) : (M - 1);
    for (int j = j_last + 1; j <= j_limit; ++j) {
      const int jm = base_is_closed ? (j % M) : j;
      if (!off_valid[jm]) continue;  // join-point: don't stop, just skip
      const double d = distSq(base[i], off[jm]);
      if (d < d_min) {
        d_min = d;
        j_min = j;
      } else if (d > d_min) {
        break;  // distance has crossed the local min — stop walking
      }
      // d == d_min: tied; keep walking. Rare in practice.
    }
    pair_for_base[i] = j_min;
  }

  // ---------------------------------------------------------------------
  // Step 5: build walked_base[m] for m in [0, M-1], filling gaps via
  // the reverse pass and tail / pre-seed anchors.
  // ---------------------------------------------------------------------
  std::vector<int> walked(M, -1);

  // (a) Direct assignments from the forward pass.
  for (int i = 0; i < N; ++i) {
    const int jm = pair_for_base[i] % M;
    walked[jm] = i;  // last write wins if two base i's hit the same jm
                     // (only possible at the closed wrap, which we
                     // overwrite intentionally — the wrap pair (N, M)
                     // is added by buildIdPairs at the end).
  }

  // (b) Reverse pass: gaps between consecutive forward-pass slots.
  // For each skipped offset, pair with whichever of {i-1, i} is
  // geometrically nearer. Once we switch from i-1 to i within a single
  // gap, we don't switch back.
  for (int i = 1; i < N; ++i) {
    const int j_prev = pair_for_base[i - 1];
    const int j_curr = pair_for_base[i];
    if (j_curr <= j_prev + 1) continue;  // no gap

    bool switched = false;
    for (int j = j_prev + 1; j < j_curr; ++j) {
      const int jm = base_is_closed ? (j % M) : j;
      if (walked[jm] >= 0) continue;  // already assigned (shouldn't happen here)
      if (!off_valid[jm]) {
        // Join-point: inherit the more-recent assignment.
        walked[jm] = switched ? i : (i - 1);
        continue;
      }
      const double d_prev = distSq(base[i - 1], off[jm]);
      const double d_curr = distSq(base[i],     off[jm]);
      if (!switched && d_prev <= d_curr) {
        walked[jm] = i - 1;
      } else {
        walked[jm] = i;
        switched = true;
      }
    }
  }

  // (c) Pre-seed anchor (open only). For closed, j_seed_rot == 0 so
  // there are no pre-seed slots.
  if (!base_is_closed) {
    for (int m = 0; m < j_seed_rot; ++m) {
      if (walked[m] < 0) walked[m] = 0;
    }
  }

  // (d) Tail fill.
  if (base_is_closed) {
    // Closed: any unassigned slot is in the wrap region (between
    // pair_for_base[N-1] and the cyclic return to seed). They all
    // pair with base[N-1] in the walked array; buildIdPairs appends
    // the wrap pair (N, M) at the end on top of this.
    for (int m = 0; m < M; ++m) {
      if (walked[m] < 0) walked[m] = N - 1;
    }
  } else {
    // Open: slots after pair_for_base[N-1] pair with base[N-1]
    // (tail forward-fill of the staircase on the base side).
    const int j_tail = pair_for_base[N - 1];
    for (int m = j_tail + 1; m < M; ++m) {
      if (walked[m] < 0) walked[m] = N - 1;
    }
  }

  // Sanity: every slot must be assigned now (defensive — should hold
  // by construction).
  for (int m = 0; m < M; ++m) {
    if (walked[m] < 0) walked[m] = 0;
  }

  // Defensive monotonization: a degenerate offset polyline can in
  // principle produce a non-monotone walked sequence (e.g. when a
  // join-point lies "out of order"). Force non-decreasing so
  // buildIdPairs sees a clean staircase input.
  for (int m = 1; m < M; ++m) {
    if (walked[m] < walked[m - 1]) walked[m] = walked[m - 1];
  }

  // ---------------------------------------------------------------------
  // Step 6: write the offset polyline + delegate id_pairs construction
  // to the same helpers as planReverseMatch.
  // ---------------------------------------------------------------------
  out.offset_points    = std::move(off);
  out.offset_resampled.assign(out.offset_points.size(), false);
  // Carry pre-resample raw points through for debug overlays. Since
  // the source sequence already IS the raw vertices, the snapshot is
  // an empty vector here — debug rendering can drop the overlay
  // for this variant.
  out.pre_resample_raw_points.clear();

  buildIdPairs(walked, N, base_is_closed,
               out.id_pairs,
               out.dropped_base_ranges_lo,
               out.dropped_base_ranges_hi);

  anchorAtZero(out.id_pairs,
               out.dropped_base_ranges_lo,
               out.dropped_base_ranges_hi);

  std::string err;
  if (!staircaseValid(out.id_pairs, &err)) return out;

  out.ok = true;
  return out;
}

// ===========================================================================
// planReverseMatchByDP — constrained monotone matcher via min-sum DP.
// See header for the algorithm sketch and Phase A prototype evidence
// (issue-20260522-dp-matcher-phase-a.md).
// ===========================================================================

namespace {

// Unit-tangent at vertex i. Centered diff for interior; one-sided at
// open endpoints; wraps for closed. Zero-length neighborhoods return
// (0, 0) — the tangent-alignment cost term degenerates harmlessly.
SPoint2 unitTangent(const std::vector<SPoint2>& pts, int i, bool closed) {
  const int n = static_cast<int>(pts.size());
  int ip, im;
  if (closed) {
    ip = (i + 1) % n;
    im = (i - 1 + n) % n;
  } else {
    ip = std::min(i + 1, n - 1);
    im = std::max(i - 1, 0);
  }
  const double tx = pts[ip].x() - pts[im].x();
  const double ty = pts[ip].y() - pts[im].y();
  const double len = std::sqrt(tx * tx + ty * ty);
  if (len <= 0.0) return SPoint2(0.0, 0.0);
  return SPoint2(tx / len, ty / len);
}

// Per-vertex tangent array.
std::vector<SPoint2> tangentArray(const std::vector<SPoint2>& pts,
                                  bool closed) {
  std::vector<SPoint2> out;
  out.reserve(pts.size());
  for (int i = 0; i < static_cast<int>(pts.size()); ++i) {
    out.push_back(unitTangent(pts, i, closed));
  }
  return out;
}

// Cumulative arclength normalized to [0, 1] per vertex (open chain on
// `pts`; the closed wrap segment is intentionally not added to u —
// callers are expected to have stripped a trailing duplicate already).
std::vector<double> cumulativeArclengthNormalized(
    const std::vector<SPoint2>& pts) {
  const int n = static_cast<int>(pts.size());
  std::vector<double> u(n, 0.0);
  if (n <= 1) return u;
  for (int i = 1; i < n; ++i) {
    const double dx = pts[i].x() - pts[i - 1].x();
    const double dy = pts[i].y() - pts[i - 1].y();
    u[i] = u[i - 1] + std::sqrt(dx * dx + dy * dy);
  }
  const double total = u.back() > 0.0 ? u.back() : 1.0;
  for (auto& v : u) v /= total;
  return u;
}

}  // namespace

ReverseMatchPlan planReverseMatchByDP(
    const std::vector<SPoint2>&        base,
    bool                               base_is_closed,
    int                                side,
    double                             dist,
    const std::vector<OffsetPolygon>&  polygons,
    const DPCostWeights*               weights) {
  (void)side;

  ReverseMatchPlan out;
  out.closed = base_is_closed;

  if (base.size() < 2 || polygons.empty() || !(dist > 0.0)) return out;

  const DPCostWeights w = weights ? *weights : DPCostWeights{};

  const int primary_idx = base_is_closed
                            ? pickPrimary(polygons, base)
                            : pickPrimaryOpen(polygons, base);
  if (primary_idx < 0) return out;
  const OffsetPolygon& primary = polygons[primary_idx];

  // Use the pre-resample raw vertices when present (matches
  // planReverseMatchByNearest's source-of-truth choice).
  const std::vector<SPoint2>& src_seq =
      primary.pre_resample_points.empty() ? primary.points
                                          : primary.pre_resample_points;

  const int M = static_cast<int>(src_seq.size());
  const int min_pts = base_is_closed ? 3 : 2;
  if (M < min_pts) return out;

  // Closed-only multi-branch diagnostics, mirrors the other matchers.
  if (base_is_closed) {
    out.primary_polygon_area = std::fabs(signedArea(primary.points));
    if (polygons.size() > 1) {
      std::vector<double> dropped;
      dropped.reserve(polygons.size() - 1);
      for (int i = 0; i < static_cast<int>(polygons.size()); ++i) {
        if (i == primary_idx) continue;
        dropped.push_back(std::fabs(signedArea(polygons[i].points)));
      }
      std::sort(dropped.begin(), dropped.end(), std::greater<double>());
      out.dropped_polygon_areas = std::move(dropped);
    }
  }

  // -------- Seed + rotate (closed only) --------
  int j_seed = 0;
  if (base_is_closed) {
    double d_seed = std::numeric_limits<double>::infinity();
    for (int m = 0; m < M; ++m) {
      const double d = distSq(base[0], src_seq[m]);
      if (d < d_seed) { d_seed = d; j_seed = m; }
    }
  }
  std::vector<SPoint2> off(M);
  for (int m = 0; m < M; ++m) {
    const int src_m = base_is_closed ? ((j_seed + m) % M) : m;
    off[m] = src_seq[src_m];
  }

  // -------- Precompute tangents + arclength --------
  const int N = static_cast<int>(base.size());
  const std::vector<SPoint2> TA = tangentArray(base, base_is_closed);
  const std::vector<SPoint2> TB = tangentArray(off,  base_is_closed);
  const std::vector<double> uA = cumulativeArclengthNormalized(base);
  const std::vector<double> uB = cumulativeArclengthNormalized(off);

  const double dist2_thick = std::max(dist * dist, w.eps);

  auto localCost = [&](int i, int j) {
    const double dx  = base[i].x() - off[j].x();
    const double dy  = base[i].y() - off[j].y();
    const double d2  = (dx * dx + dy * dy) / dist2_thick;
    const double dpu = uA[i] - uB[j];
    const double prog = dpu * dpu;
    const double cos_ang = TA[i].x() * TB[j].x() + TA[i].y() * TB[j].y();
    const double tang = 1.0 - std::fabs(cos_ang);
    const double rx = off[j].x() - base[i].x();
    const double ry = off[j].y() - base[i].y();
    const double r2 = rx * rx + ry * ry;
    const double r_dot_t = rx * TA[i].x() + ry * TA[i].y();
    const double norm_pen = (r_dot_t * r_dot_t) / (r2 + w.eps);
    return w.wd * d2 + w.wu * prog + w.wt * tang + w.wn * norm_pen;
  };

  // -------- DP fill --------
  constexpr double INF = std::numeric_limits<double>::infinity();
  std::vector<std::vector<double>> D(N, std::vector<double>(M, INF));
  // Backpointers encoded as 0=diag, 1=from(i-1,j), 2=from(i,j-1).
  std::vector<std::vector<unsigned char>> P(N, std::vector<unsigned char>(M, 0));

  D[0][0] = localCost(0, 0);
  for (int j = 1; j < M; ++j) {
    D[0][j] = D[0][j - 1] + localCost(0, j) + w.gap;
    P[0][j] = 2;
  }
  for (int i = 1; i < N; ++i) {
    D[i][0] = D[i - 1][0] + localCost(i, 0) + w.gap;
    P[i][0] = 1;
  }
  for (int i = 1; i < N; ++i) {
    for (int j = 1; j < M; ++j) {
      const double c = localCost(i, j);
      const double cd = D[i - 1][j - 1] + c;
      const double cu = D[i - 1][j]     + c + w.gap;
      const double cl = D[i][j - 1]     + c + w.gap;
      double best = cd;
      unsigned char p = 0;
      if (cu < best) { best = cu; p = 1; }
      if (cl < best) { best = cl; p = 2; }
      D[i][j] = best;
      P[i][j] = p;
    }
  }

  // -------- Backtrack: collect path (i, j) from (0,0) to (N-1, M-1) --------
  std::vector<std::pair<int, int>> path;
  path.reserve(N + M);
  {
    int i = N - 1, j = M - 1;
    while (true) {
      path.emplace_back(i, j);
      if (i == 0 && j == 0) break;
      const unsigned char p = P[i][j];
      if (p == 0)      { --i; --j; }
      else if (p == 1) { --i; }
      else             { --j; }
    }
    std::reverse(path.begin(), path.end());
  }

  // walked[m] = largest base index seen at offset slot m on the path.
  std::vector<int> walked(M, -1);
  for (const auto& s : path) {
    const int i = s.first;
    const int j = s.second;
    if (j >= 0 && j < M && i > walked[j]) walked[j] = i;
  }
  // Fill any j not visited (shouldn't happen since we walk continuously).
  int last = 0;
  for (int j = 0; j < M; ++j) {
    if (walked[j] < 0) walked[j] = last;
    else last = walked[j];
  }
  // Defensive monotonization.
  for (int m = 1; m < M; ++m) {
    if (walked[m] < walked[m - 1]) walked[m] = walked[m - 1];
  }

  // -------- Emit id_pairs + index-gap dropped ranges --------
  out.offset_points    = std::move(off);
  out.offset_resampled.assign(out.offset_points.size(), false);
  out.pre_resample_raw_points.clear();

  buildIdPairs(walked, N, base_is_closed,
               out.id_pairs,
               out.dropped_base_ranges_lo,
               out.dropped_base_ranges_hi);

  anchorAtZero(out.id_pairs,
               out.dropped_base_ranges_lo,
               out.dropped_base_ranges_hi);

  // -------- Geometric refinement of dropped ranges --------
  // Per Phase A §3.1: a DP diagonal pair can still violate the
  // 1.5·dist envelope (e.g. mh104_te_only base[4]). Union the
  // index-gap drops with a per-base-vertex foot-of-perpendicular pass
  // against the offset polyline — this mirrors `attributeSource`'s
  // gate symmetrically and avoids false positives at miter corners
  // (point-to-point base→off-corner distance can exceed dist·sqrt(2)
  // even when the perpendicular distance to the nearest offset
  // segment is just dist).
  {
    const double r2 = (1.5 * dist) * (1.5 * dist);
    std::vector<unsigned char> drop(N, 0);
    // Phase A §3.1 criterion: per-pair point-to-point distance. The DP
    // pairing for a healthy 1:1 region has |base[bi] - off[oj]| ≈ dist;
    // when DP picks a diagonal at a cusp / pinch where inset trimming
    // removed the geometric correspondence, the matched pair distance
    // shoots above 1.5·dist — that is the dropped signal Phase A
    // identified for mh104_te_only base[4].
    for (std::size_t k = 0; k < out.id_pairs.size(); ++k) {
      const int bi = out.id_pairs[k].base;
      const int oj = out.id_pairs[k].offset;
      if (bi < 0 || bi >= N) continue;
      if (oj < 0 || oj >= static_cast<int>(out.offset_points.size())) continue;
      const double dx = base[bi].x() - out.offset_points[oj].x();
      const double dy = base[bi].y() - out.offset_points[oj].y();
      if (dx * dx + dy * dy > r2) drop[bi] = 1;
    }
    // Merge with existing ranges.
    for (std::size_t k = 0; k < out.dropped_base_ranges_lo.size(); ++k) {
      const int lo = out.dropped_base_ranges_lo[k];
      const int hi = out.dropped_base_ranges_hi[k];
      for (int b = std::max(lo, 0); b <= std::min(hi, N - 1); ++b) {
        drop[b] = 1;
      }
    }
    out.dropped_base_ranges_lo.clear();
    out.dropped_base_ranges_hi.clear();
    int b = 0;
    while (b < N) {
      if (!drop[b]) { ++b; continue; }
      int lo = b;
      while (b < N && drop[b]) ++b;
      out.dropped_base_ranges_lo.push_back(lo);
      out.dropped_base_ranges_hi.push_back(b - 1);
    }
  }

  std::string err;
  if (!staircaseValid(out.id_pairs, &err)) return out;

  out.ok = true;
  return out;
}

// ===========================================================================
// rebuildBaseOffsetMapFromGeometry — derive staircase from current geometry.
// See header for full contract. Implementation strategy: synthesize a
// single-polygon `OffsetPolygon` from the offset polyline (computing
// per-vertex `OffsetVertexSource` via foot-of-perpendicular projection
// onto the base, with the same 1.5·dist acceptance gate as
// `attributeSource` in offset_clipper2.cpp), then hand it to
// `planReverseMatchByNearest`. This reuses the existing primary-pick
// and id_pairs building helpers and gives parity-by-construction with
// the original Clipper2 → reverse-match path when the offset polyline
// is unmodified.
// ===========================================================================

namespace {

OffsetVertexSource attributeFootToBase(const SPoint2& q,
                                       const std::vector<SPoint2>& base,
                                       bool base_is_closed,
                                       double source_radius) {
  const int n_v = static_cast<int>(base.size());
  if (n_v < 2) return {-1, 0.0};
  const int n_s = base_is_closed ? n_v : (n_v - 1);
  OffsetVertexSource best{-1, 0.0};
  double best_d = std::numeric_limits<double>::infinity();
  for (int i = 0; i < n_s; ++i) {
    const int j  = (base_is_closed && i == n_v - 1) ? 0 : i + 1;
    const auto& a = base[i];
    const auto& b = base[j];
    const double dx = b.x() - a.x();
    const double dy = b.y() - a.y();
    const double len2 = dx * dx + dy * dy;
    double u;
    if (len2 == 0.0) {
      u = 0.0;
    } else {
      u = ((q.x() - a.x()) * dx + (q.y() - a.y()) * dy) / len2;
      if (u < 0.0) u = 0.0;
      if (u > 1.0) u = 1.0;
    }
    const double fx  = a.x() + u * dx;
    const double fy  = a.y() + u * dy;
    const double rdx = q.x() - fx;
    const double rdy = q.y() - fy;
    const double d   = std::sqrt(rdx * rdx + rdy * rdy);
    if (d < best_d) {
      best_d = d;
      best   = {i, u};
    }
  }
  if (best_d > source_radius) return {-1, 0.0};
  return best;
}

}  // namespace

PairingAlgo readPairingAlgoEnv() {
  // Default = SegmentProjection. This honors plan-20260522-staircase-
  // dp-matcher.md §5 invariant #2 ("integration 29/5 unchanged under
  // default"): the previous `PREVABS_USE_NEAREST_PAIRING` helper
  // returned false on unset, which routed through `planReverseMatch`
  // (segment projection). Phase 4 baseline (29 pass / 5 fail) was
  // measured under that route. Plan §2.2's narrative claim of
  // "默认 nearest 不变" contradicts §5 invariant #2; the invariant
  // wins (see issue-20260522-dp-matcher-phase-c.md §3.1).
  static const PairingAlgo cached = [] {
    const char* raw = std::getenv("PREVABS_PAIRING_ALGO");
    if (!raw || !*raw) return PairingAlgo::SegmentProjection;
    std::string s(raw);
    for (auto& c : s) c = static_cast<char>(std::tolower(c));
    if (s == "nearest") return PairingAlgo::Nearest;
    if (s == "dp") return PairingAlgo::DP;
    if (s == "segment" || s == "seg" || s == "segment_projection") {
      return PairingAlgo::SegmentProjection;
    }
    // Unknown / typo: keep the current default rather than silently
    // breaking production. Phase D logging surfaces the choice.
    return PairingAlgo::SegmentProjection;
  }();
  return cached;
}

ReverseMatchPlan rebuildBaseOffsetMapFromGeometry(
    const std::vector<SPoint2>&  base,
    const std::vector<SPoint2>&  offset,
    bool                         base_is_closed,
    int                          side,
    double                       dist,
    PairingAlgo                  algo) {
  ReverseMatchPlan empty;
  empty.closed = base_is_closed;

  if (base.size() < 2 || offset.size() < 2 || !(dist > 0.0)) return empty;

  // Drop a trailing-duplicate offset vertex on closed inputs (the PreVABS
  // Baseline convention is to repeat the first vertex at the end). For
  // open inputs the front/back are expected to be distinct end-points
  // already; leave the sequence untouched.
  std::vector<SPoint2> off = offset;
  if (base_is_closed && off.size() >= 2) {
    const auto& f = off.front();
    const auto& b = off.back();
    if (f.x() == b.x() && f.y() == b.y()) {
      off.pop_back();
    }
  }
  if (off.size() < 2) return empty;

  // Synthesize a single-polygon OffsetPolygon from the offset polyline.
  // `points` holds the raw vertices; `sources` is reconstructed by
  // projecting each offset vertex onto the base polyline with the same
  // 1.5·dist acceptance gate `attributeSource` uses. `resampled` is
  // all-false (we have no resample provenance for an externally-supplied
  // polyline) and `pre_resample_points` is empty so
  // planReverseMatchByNearest walks `points` directly.
  OffsetPolygon poly;
  poly.points    = off;
  poly.is_closed = base_is_closed;
  poly.resampled.assign(off.size(), false);
  poly.sources.reserve(off.size());
  const double radius = 1.5 * dist;
  for (const auto& p : off) {
    poly.sources.push_back(
        attributeFootToBase(p, base, base_is_closed, radius));
  }

  const std::vector<OffsetPolygon> polygons = {std::move(poly)};
  switch (algo) {
    case PairingAlgo::SegmentProjection:
      return planReverseMatch(base, base_is_closed, side, dist, polygons);
    case PairingAlgo::DP:
      return planReverseMatchByDP(base, base_is_closed, side, dist, polygons);
    case PairingAlgo::Nearest:
      break;
  }
  return planReverseMatchByNearest(base, base_is_closed, side, dist, polygons);
}

// ===========================================================================
// Stage E pre-trim helpers (plan-20260522-stage-e-pretrim.md §1.2).
//
// Removes a contiguous interior thin-cusp run from an OPEN base polyline
// before Clipper2 inset, eliminating the M ≪ N degeneracy that causes
// downstream gmsh edge-recovery failures on thin-TE airfoils. Closed
// inputs are deliberately not handled (Phase A §3 evidence: PreVABS
// splits closed airfoils into open per-segment offsets, so closed cusp
// is not a real production case).
//
// All three helpers are pure logic, no PDCEL / no Clipper2 dependency,
// so they can be tested in isolation alongside the bridge.
// ===========================================================================

bool extractSingleInteriorRun(const std::vector<bool>& thin_mask,
                              ThinRun* out) {
  if (!out) return false;
  const int n = static_cast<int>(thin_mask.size());
  if (n < 3) return false;  // need at least one interior vertex
  // Endpoints must not be thin (caller's contract; defensive check).
  if (thin_mask.front() || thin_mask.back()) return false;

  // Scan for runs of true.
  int n_runs = 0;
  int lo = -1;
  int hi = -1;
  int i = 0;
  while (i < n) {
    if (!thin_mask[i]) { ++i; continue; }
    const int run_lo = i;
    while (i < n && thin_mask[i]) ++i;
    const int run_hi = i - 1;
    ++n_runs;
    if (n_runs > 1) return false;  // multiple disjoint runs: fallback
    lo = run_lo;
    hi = run_hi;
  }
  if (n_runs != 1) return false;
  // Strictly interior (Phase A scope: leading/trailing thin not handled).
  if (lo <= 0 || hi >= n - 1) return false;
  out->lo = lo;
  out->hi = hi;
  return true;
}

std::vector<SPoint2> buildTrimmedOpenPolyline(
    const std::vector<SPoint2>& base_pts, const ThinRun& run) {
  const int n = static_cast<int>(base_pts.size());
  std::vector<SPoint2> out;
  if (run.lo <= 0 || run.hi >= n - 1 || run.lo > run.hi) {
    // Defensive: contract violation — return empty so caller's check
    // (size < 2) early-outs cleanly.
    return out;
  }
  out.reserve(n - (run.hi - run.lo + 1));
  for (int k = 0; k < run.lo; ++k)       out.push_back(base_pts[k]);
  for (int k = run.hi + 1; k < n; ++k)   out.push_back(base_pts[k]);
  return out;
}

void remapBaseSegToOriginal(std::vector<OffsetPolygon>& polygons,
                            const ThinRun& run) {
  // Trimmed-input segment index → original-base segment index:
  //   k < run.lo - 1           → k                    (preserved leading)
  //   k == run.lo - 1          → -1                   (bridge segment)
  //   k >= run.lo              → k + (run.hi - run.lo + 1)  (preserved trailing)
  const int gap = run.hi - run.lo + 1;
  for (auto& poly : polygons) {
    for (auto& src : poly.sources) {
      if (src.base_seg < 0) continue;  // already unattributed (Clipper2 join)
      if (src.base_seg < run.lo - 1) {
        // No change.
      } else if (src.base_seg == run.lo - 1) {
        src.base_seg = -1;  // bridge chord — no original correspondence
        src.base_u   = 0.0;
      } else {
        src.base_seg += gap;
      }
    }
  }
}

}  // namespace geo
}  // namespace prevabs
