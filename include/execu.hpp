#pragma once

#include <string>
#include "PModel.hpp"
#include "utilities.hpp"

// Run the solver; true only if it exited with code 0 within the timeout.
bool runVABS(const std::string &, const std::vector<std::string> &);
bool runSC(const std::string &, const std::vector<std::string> &);
void runGmsh(const std::string &geo, const std::string &msh, const std::string &opt);
