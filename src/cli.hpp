// SPDX-License-Identifier: MIT
#pragma once

#include <iosfwd>
#include <string>
#include <vector>

#include "scan.hpp"

namespace logx {

/// Runs the program with these arguments. Returns 0, or 1 or 2 after writing an error.
int run(const std::vector<std::string>& args, std::ostream& out, std::ostream& err,
        ScanOptions options = {});

}  // namespace logx
