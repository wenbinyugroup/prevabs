#include "dcel/PDCELFace.hpp"

#include "CurveFrameLookup.hpp"
#include "Material.hpp"
#include "PArea.hpp"
#include "dcel/PDCELHalfEdge.hpp"
#include "dcel/PDCELUtils.hpp"
#include "dcel/PDCELVertex.hpp"
#include "plog.hpp"
#include "utilities.hpp"

#include "geo_types.hpp"
#include <sstream>
#include <string>
#include <vector>

namespace dcel {

void syncPDCELFaceLogName(PDCELFace *f, const std::string &name) {
  if (f != nullptr) {
    f->setLogName(name);
  }
}

PDCELFace::PDCELFace() {
  _outer = nullptr;
  _area = nullptr;
  _material = nullptr;
  _layertype = nullptr;

  _y2 = SVector3(0, 1, 0);

  _is_bounded = true;
}

PDCELFace::PDCELFace(PDCELHalfEdge *outer) {
  _outer = outer;
  _area = nullptr;
  _material = nullptr;
  _layertype = nullptr;

  _y2 = SVector3(0, 1, 0);

  _is_bounded = true;
}

PDCELFace::PDCELFace(PDCELHalfEdge *outer, bool build) {
  _outer = outer;
  _area = nullptr;
  _material = nullptr;
  _layertype = nullptr;

  _y2 = SVector3(0, 1, 0);

  _is_bounded = build;
}

std::string PDCELFace::label() const {
  std::stringstream ss;
  ss << "f#" << _id;
  return ss.str();
}

std::string PDCELFace::displayLabel() const {
  if (_log_name.empty()) {
    return label();
  }
  return label() + " [" + _log_name + "]";
}

void PDCELFace::print(bool verbose) {
  if (!verbose) {
    return;
  }
  PLOG(debug) << label() << (_is_bounded ? " bounded" : " unbounded");
  // Print the outer boundary
  if (_outer == nullptr) {
    PLOG(debug) << label() << ": outer boundary is nullptr";
  } else {
    PLOG(debug) << label() << ": outer boundary";
    walkLoopWithLimit(_outer, [](PDCELHalfEdge *he) {
      PLOG(debug) << he->printString();
    });

    for (auto _inner : _inners) {
      PLOG(debug) << label() << ": inner boundary";
      walkLoopWithLimit(_inner, [](PDCELHalfEdge *he) {
        PLOG(debug) << he->printString();
      });
    }
  }

  if (_layertype != nullptr) {
    PLOG(debug) << "layer type: " << _layertype;
  }

  std::cout << std::endl;
}

PDCELHalfEdge *PDCELFace::getOuterHalfEdgeWithSource(PDCELVertex *v) {
  PDCELHalfEdge *he = _outer;
  int _iter = 0;
  do {
    if (++_iter > kDCELLoopHardCap) {
      throw std::runtime_error(
          "DCEL loop walk exceeded " + std::to_string(kDCELLoopHardCap) +
          " iterations in getOuterHalfEdgeWithSource at " +
          _outer->printString());
    }
    if (he->source() == v) {
      return he;
    }
    he = he->next();
  } while (he != _outer);

  return nullptr;
}

PDCELHalfEdge *PDCELFace::getOuterHalfEdgeWithTarget(PDCELVertex *v) {
  PDCELHalfEdge *he = _outer;
  int _iter = 0;
  do {
    if (++_iter > kDCELLoopHardCap) {
      throw std::runtime_error(
          "DCEL loop walk exceeded " + std::to_string(kDCELLoopHardCap) +
          " iterations in getOuterHalfEdgeWithTarget at " +
          _outer->printString());
    }
    if (he->source() == v) {
      return he->prev();
    }
    he = he->next();
  } while (he != _outer);

  return nullptr;
}

PDCELHalfEdge *PDCELFace::getInnerHalfEdgeWithSource(PDCELVertex *v) {
  for (auto inner : _inners) {
    PDCELHalfEdge *he = inner;
    int _iter = 0;
    do {
      if (++_iter > kDCELLoopHardCap) {
        throw std::runtime_error(
            "DCEL loop walk exceeded " + std::to_string(kDCELLoopHardCap) +
            " iterations in getInnerHalfEdgeWithSource at " +
            inner->printString());
      }
      if (he->source() == v) {
        return he;
      }
      he = he->next();
    } while (he != inner);
  }

  return nullptr;
}

PDCELHalfEdge *PDCELFace::getInnerHalfEdgeWithTarget(PDCELVertex *v) {
  for (auto inner : _inners) {
    PDCELHalfEdge *he = inner;
    int _iter = 0;
    do {
      if (++_iter > kDCELLoopHardCap) {
        throw std::runtime_error(
            "DCEL loop walk exceeded " + std::to_string(kDCELLoopHardCap) +
            " iterations in getInnerHalfEdgeWithTarget at " +
            inner->printString());
      }
      if (he->source() == v) {
        return he->prev();
      }
      he = he->next();
    } while (he != inner);
  }

  return nullptr;
}

double PDCELFace::theta1At(const SPoint2 &p) {
  if (_frame_curve == nullptr) return _theta1;
  return calcTheta1Fromy2(_frame_curve->yAxisAt(p, /*split_corners*/ true));
}

double PDCELFace::calcTheta1Fromy2(SVector3 v, bool deg) {
  double theta1 = atan2(v[2], v[1]);
  if (deg) {
    theta1 = rad2deg(theta1);
  }
  return theta1;
}

SVector3 PDCELFace::calcy2FromTheta1(double theta1, bool deg) {
  if (deg) {
    theta1 = deg2rad(theta1);
  }
  return SVector3(0, cos(theta1), sin(theta1));
}

}  // namespace dcel
