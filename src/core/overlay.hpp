// SPDX-License-Identifier: MIT
// Text in the picture, the same in both hosts.
#pragma once

#include <string>
#include <vector>

#include "core/decision.hpp"
#include "core/picture.hpp"

namespace deblends {

// The lines that explain the decision for source frame n.
std::vector<std::string> describe(int n, const std::string& omode, const Choice& c, double thresh);

// White on black in the upper left corner of a YUV picture; format.bits = 8..16, or 32 for float samples.
void drawText(const PlaneOut (&planes)[3], const Picture& format, const std::vector<std::string>& lines);

}  // namespace deblends
