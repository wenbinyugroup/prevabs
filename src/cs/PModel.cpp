#include "PModel.hpp"

#include "PModelIO.hpp"
#include "CrossSection.hpp"
#include "Material.hpp"
#include "globalConstants.hpp"
#include "globalVariables.hpp"
#include "overloadOperator.hpp"
#include "execu.hpp"
#include "utilities.hpp"
#include "plog.hpp"

#include "GmshApi.hpp"


#include <cstdio>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <string>

using namespace dcel;  // phase 0: DCEL types moved to namespace dcel

namespace {

std::string makeSnapshotFileName(const std::string &snapshot_tag) {
  return config.file_directory + config.file_base_name + "_debug_"
      + sanitizeFilenameToken(snapshot_tag) + ".geo_unrolled";
}

} // namespace

PModel::PModel(std::string name) {
  _name = name;
  _global_mesh_size = 1.0;
  _element_type = 1;
  _element_shape = 3;
  _transfinite_auto = true;
  _transfinite_corner_angle = PI;
  _transfinite_recombine = true;
  _recombine = true;
  _recombine_angle = 45.0;
}





void PModel::initialize() {

  gmsh::initialize();

  // Control Gmsh's own console output (meshing progress, info lines, etc.).
  // Level: 0=silent, 1=errors, 2=warnings, 3=info (default), 5=debug.
  // Controlled via --gmsh-verbosity; defaults to 2 (warnings).
  gmsh::option::setNumber("General.Verbosity", config.app.gmsh_verbosity);

}





void PModel::finalize() {

  gmsh::finalize();
  // GmshFinalize();

}





void PModel::setCurvatures(double k1, double k2, double k3) {
  _analysis_curvatures.push_back(k1);
  _analysis_curvatures.push_back(k2);
  _analysis_curvatures.push_back(k3);
}





void PModel::setObliques(double cos11, double cos21) {
  _analysis_obliques.push_back(cos11);
  _analysis_obliques.push_back(cos21);
}





// addLayerType — implemented inline in PModel.hpp, delegating to MaterialRepository.










void PModel::summary() {
  if (config.debug_level < DebugLevel::summary) {
    return;
  }

  // std::cout << std::fixed;
  if (scientific_format) {
    std::cout << std::scientific;
  }

  // std::cout << doubleLine80 << std::endl << std::endl;
  PLOG(info) << doubleLine80;

  // std::cout << markInfo << " SUMMARY" << std::endl << std::endl;
  PLOG(info) << "SUMMARY";

  // std::cout << doubleLine80 << std::endl;
  PLOG(info) << doubleLine80;

  // std::cout << "BASEPOINTS" << std::setw(8) << basepoints.size() <<
  // std::endl; std::cout << singleLine80 << std::endl; std::cout <<
  // std::setw(16) << "Name" << std::setw(16) << "X" << std::setw(16)
  //           << "Y" << std::endl;
  // for (auto bp : basepoints)
  //   std::cout << bp << std::endl;
  PLOG(info) << "summary of base points";
  for (auto bp : _geo_repo.vertices()) {
    std::stringstream ss;
    ss << bp;
    PLOG(info) << ss.str();
  }

  // std::cout << doubleLine80 << std::endl;
  PLOG(info) << doubleLine80;

  // std::cout << "BASELINES" << std::setw(8) << _baselines.size() << std::endl;
  // std::cout << singleLine80 << std::endl;
  // std::cout << std::setw(16) << "Name" << std::setw(16) << "Type"
  //           << std::setw(16) << "# Points" << std::endl;
  // for (auto bl : _baselines)
  //   std::cout << std::setw(16) << bl->getName() << std::setw(16)
  //             << bl->getType() << std::setw(16) << bl->getNumberOfBasepoints()
  //             << std::endl;
  PLOG(info) << "summary of base lines";
  for (auto bsl : _geo_repo.baselines()) {
    bsl->print();
  }

  // std::cout << doubleLine80 << std::endl;
  PLOG(info) << doubleLine80;

  std::cout << "MATERIALS" << std::setw(8) << _mat_repo.numMaterials() << std::endl;
  std::cout << singleLine80 << std::endl;
  std::cout << std::setw(16) << "ID" << std::setw(16) << "Name" << std::setw(32)
            << "Type" << std::setw(16) << "Density" << std::endl;
  for (auto m : _mat_repo.materials())
    std::cout << std::setw(16) << m->id() << std::setw(16) << m->getName()
              << std::setw(32) << m->getType() << std::setw(16)
              << m->getDensity() << std::endl;

  // std::cout << doubleLine80 << std::endl;
  PLOG(info) << doubleLine80;

  std::cout << "LAYER TYPES" << std::setw(8) << _mat_repo.numLayerTypes() << std::endl;
  std::cout << singleLine80 << std::endl;
  std::cout << std::setw(16) << "ID" << std::setw(16) << "Material ID"
            << std::setw(16) << "Angle" << std::setw(16) << "Material Name"
            << std::endl;
  for (auto plt : _mat_repo.layertypes())
    std::cout << plt << std::endl;

  std::cout << doubleLine80 << std::endl;

  std::cout << "LAYUPS" << std::setw(8) << _mat_repo.layups().size() << std::endl;
  std::cout << singleLine80 << std::endl;
  std::cout << std::setw(32) << "Name" << std::setw(16) << "# Plies"
            << std::setw(16) << "Thickness" << std::endl;
  for (auto l : _mat_repo.layups())
    std::cout << std::setw(32) << l->getName() << std::setw(16)
              << l->getPlies().size() << std::setw(16) << l->getThickness()
              << std::endl;

  PLOG(info) << "summary of layups";
  for (auto lyp : _mat_repo.layups()) {
    lyp->print();
  }

  // std::cout << doubleLine80 << std::endl;
  PLOG(info) << doubleLine80;

  PLOG(info) << "summary of components";
  for (auto cmp : _cross_section->components()) {
    cmp->print();
  }
}





void PModel::build() {
  PLogContext build_context("build geometry");
  _dcel = new PDCEL();
  // Inject the model-scale geometry tolerance (finalized by the cross-section
  // reader before build) and the verbose-dump gate, replacing the DCEL's
  // former direct reads of the global GEO_TOL / config.debug_level.
  _dcel->setGeoTol(GEO_TOL);
  _dcel->setVerboseDump(config.debug_level >= DebugLevel::geo);
  _dcel->initialize();

  BuilderConfig bcfg{
    config.debug_level, config.tool, config.app.tol, config.app.geo_tol,
    _dcel, this
  };
  bcfg.model = this;
  setFaceName(_dcel->faces().front(), "background");

  // for (auto cs : crosssections) {
  //   cs->build();
  // }
  _cross_section->build(bcfg);

  // _dcel->print_dcel();

  // _dcel->vertextree()->printInOrder();

  _dcel->fixGeometry(bcfg.geo_tol);
}




void PModel::plotGeoDebug(bool create_gmsh_geo) {

  debug_plot_count++;
  std::string fn_base =
      config.file_directory + config.file_base_name + "_debug";
  std::string fn_geo =
      fn_base + "_" + std::to_string(debug_plot_count) + ".geo_unrolled";

  if (create_gmsh_geo) {
    createGmshGeo();
    // Commit pending geo entities so gmsh::write can see them.
    gmsh::model::geo::synchronize();
    writeGmshGeo(fn_geo);
    if (debug_plot_count == 1) {
      writeGmshOpt(fn_base);
    }
    // Remove the current model (clears all accumulated geo entities and resets
    // the tag counter) then create a fresh one for the next debug snapshot.
    gmsh::model::remove();
    gmsh::model::add("");
  } else {
    writeGmshGeo(fn_geo);
    if (debug_plot_count == 1) {
      writeGmshOpt(fn_base);
    }
  }

  _gmsh_vertex_tags.clear();
  _gmsh_edge_tags.clear();
  _gmsh_face_tags.clear();
  _gmsh_collapsed_halfedges.clear();
  _gmsh_face_embedded_vertex_tags.clear();
  _gmsh_face_embedded_edge_tags.clear();
  _gmsh_face_physical_group_tags.clear();

}

void plotGeoSnapshotImpl(
    PModel *model, const std::string &snapshot_tag, bool create_gmsh_geo) {
  const std::string fn_geo = makeSnapshotFileName(snapshot_tag);
  PLOG(info) << "writing debug snapshot: " << fn_geo;

  if (create_gmsh_geo) {
    model->createGmshGeo();
    gmsh::model::geo::synchronize();
    model->writeGmshGeo(fn_geo);
    gmsh::model::remove();
    gmsh::model::add("");
  } else {
    model->writeGmshGeo(fn_geo);
  }

  model->_gmsh_vertex_tags.clear();
  model->_gmsh_edge_tags.clear();
  model->_gmsh_face_tags.clear();
  model->_gmsh_collapsed_halfedges.clear();
  model->_gmsh_face_embedded_vertex_tags.clear();
  model->_gmsh_face_embedded_edge_tags.clear();
  model->_gmsh_face_physical_group_tags.clear();
}




void PModel::homogenize() {
  try {
    PLogContext homogenize_context("homogenize");

    {
      // ================
      // READ INPUT FILES
      PLogContext read_inputs_context("read input files");
      PLogSection read_inputs_section(
          DebugLevel::phase, "phase", "read input files");
        PLOG(info) << "reading input files";

      readInputMain(config.main_input, config.file_directory, this);
      // pmodel->summary(g_msg);

      PLOG(info) << "reading input files -- done";
    }

    {
      // ==============
      // BUILD GEOMETRY
      PLogContext build_shape_context("build shape");
      PLogSection build_shape_section(
          DebugLevel::phase, "phase", "build shape");
        PLOG(info) << "building the shape";

      build();

      PLOG(info) << "building the shape -- done";
    }

    {
      // ================
      // MODELING IN GMSH
      PLogContext gmsh_context("build Gmsh model");
      PLogSection gmsh_section(
          DebugLevel::phase, "phase", "build Gmsh model");

        PLOG(info) << "modeling in Gmsh";

      buildGmsh();

      PLOG(info) << "modeling in Gmsh -- done";
    }

    // ===================
    // WRITE SG INPUT FILE

    // if (config.analysis_tool != 3) {
    if (!config.integrated_solver) {
      PLogContext write_outputs_context("write outputs");
      PLogSection write_outputs_section(
          DebugLevel::phase, "phase", "write outputs");
            PLOG(info) << "writing outputs";

      if (config.plot) {
        writeGmsh(config.file_directory + config.file_base_name);
      }
      WriterConfig wcfg{config.tool, config.isDehomo(), config.tool_ver, config.file_name_vsc};
      writeSG(config.file_name_vsc, wcfg);

      if (_itf_output) {
        // Write supplement files
        writeSupp();
      }

            PLOG(info) << "writing outputs -- done";
    }
  }
  catch (std::exception &exception) {
    throw std::runtime_error(
      std::string("homogenization failed: ") + exception.what()
    );
  }
}









void PModel::dehomogenize() {
  PLogContext dehomogenize_context("dehomogenize");
    PLOG(info) << "dehomogenizing...";

  // Read cs xml file
  readInputMain(config.main_input, config.file_directory, this);


  // Write glb file
  std::string s_file_name_glb;
  s_file_name_glb = config.file_name_vsc + ".glb";
  writeGLB(s_file_name_glb);


  // Do dehomogenization/failure analysis
  // if (config.execute) {
  //   run(pmessage);
  // }
}









bool PModel::run() {
  PLogContext run_context("run solver");

    PLOG(info) << "running " + config.tool_name + " for " + config.msg_analysis;
  PLOG(info) << " [" + config.tool_name + " Messages] ";


  std::vector<std::string> cmd_args;
  bool ok = true;

  if (config.isVABS()) {
    cmd_args.push_back(config.file_name_vsc);
    {
      if (config.isDehomo()) {
        config.vabs_option = (config.mode == AnalysisMode::DehomogenizationNL) ? "1" : "2";
      }
      if (!config.vabs_option.empty()) {
        cmd_args.push_back(config.vabs_option);
      }
      if (_pp_data.load_cases.size() > 1) {
        cmd_args.push_back(std::to_string(_pp_data.load_cases.size()));
      }

      ok = runVABS(config.app.tools.vabs, cmd_args);
    }
  }

  else if (config.isSC()) {
    cmd_args.push_back(config.file_name_vsc);
    // SwiftComp
    if (_analysis_model_dim == 1) {
      cmd_args.push_back("1D");
    }
    else if (_analysis_model_dim == 2) {
      cmd_args.push_back("2D");
    }
    else if (_analysis_model_dim == 3) {
      cmd_args.push_back("3D");
    }
    cmd_args.push_back(config.sc_option);
    ok = runSC(config.app.tools.swiftcomp, cmd_args);

  }


  PLOG(info) << " [" + config.tool_name + " Messages End] ";
    PLOG(info) << "running " + config.tool_name + " for " + config.msg_analysis + " -- done";
  return ok;
}









void PModel::plot(const std::function<void()> &before_gui) {
  PLogContext plot_context("plot results");
  if (config.isRecovery()) {
    plotDehomo();
    // pmessage->printBlank();
    // PLOG(info) << pmessage->message("post-processing recover results");


    // if (config.analysis_tool == 1) {
    //   postVABS(pmessage);
    // }
    // else if (config.analysis_tool == 2) {
    //   postSCDehomo();
    // }


    // PLOG(info) << pmessage->message("post-processing recover results -- done");
    // pmessage->printBlank();
  }


    PLOG(info) << "running Gmsh for visualization";

  // Recovery/failure plotting writes a standalone .msh file. Load it into the
  // current Gmsh session before applying the .opt view settings.
  if ((config.isRecovery() || config.isFailure()) &&
      !config.file_name_msh.empty()) {
    PLOG(info) << "loading gmsh .msh file: " + config.file_name_msh;
    gmsh::open(config.file_name_msh);
  }

  // Load the opt file (view options) and open the FLTK GUI via the Gmsh API.
  // This avoids requiring a separate `gmsh` executable on PATH.
  if (!config.file_name_opt.empty()) {
    PLOG(info) << "loading gmsh .opt file: " + config.file_name_opt;
    gmsh::merge(config.file_name_opt);
  }
  if (!config.no_popup) {
    if (before_gui) {
      before_gui();
    }
    gmsh::fltk::run();
  }
}









// ===================================================================
//
// Private helper functions
//
// ===================================================================

// int PModel::indexGmshElements() {
//   int index = 0;
//   // for (auto fit = _gmodel->firstFace(); fit != _gmodel->lastFace(); ++fit) {
//   for (auto pf : _dcel->faces()) {
//     if (pf->gface() != nullptr) {
//       for (auto ele : pf->gface()->triangles) {
//         index++;
//         _gmodel->setMeshElementIndex(ele, index);
//       }
//     }
//   }
//   return index;
// }
