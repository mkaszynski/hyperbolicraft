#pragma once

#include "mobile_touch.hpp"

#include <array>
#include <vector>

namespace hc {

struct TouchVertex {
    float x, y;
    std::array<float, 4> color;
};

std::vector<TouchVertex> touch_overlay(const MobileTouchController& controller, bool in_world);

}  // namespace hc
