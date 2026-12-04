#pragma once

#include "projection.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <numbers>

namespace hc {

inline constexpr double half_vertical_fov = 32.5 * std::numbers::pi / 180.0;
inline constexpr double near_plane = .035;
inline constexpr double far_plane = 64;

struct ViewCone {
    ViewCone(double pitch, double aspect, double margin = 1.0) {
        const double c = std::cos(pitch);
        const double s = std::sin(pitch);
        const double vertical = margin*std::tan(half_vertical_fov);
        const double horizontal = vertical*aspect;
        planes_ = {{{0, c, s, near_plane}, {1, horizontal*c, horizontal*s, 0},
            {-1, horizontal*c, horizontal*s, 0}, {0, vertical*c-s, vertical*s+c, 0},
            {0, vertical*c+s, vertical*s-c, 0}}};
        // The tangent map preserves radial distances and contracts transverse
        // distances. The world-space tile radius therefore bounds its image.
        static const double radius = std::acosh(square_point(0, 0)[0])/edge_length;
        for (auto& plane : planes_) {
            plane.support = radius*std::hypot(plane.x, plane.z);
        }
    }

    bool intersects(const Vec& center, double bottom, double top) const {
        const auto view = project_for_camera(center, 0);
        for (const auto& plane : planes_) {
            const double height = plane.y >= 0 ? top : bottom;
            const double projection = plane.x*view.x + plane.z*view.forward + plane.y*height;
            if (projection + plane.support < plane.offset) return false;
        }
        return true;
    }

private:
    struct Plane {
        double x, z, y, offset;
        double support{};
    };
    std::array<Plane, 5> planes_{};
};

class ViewBudget {
public:
    static constexpr std::size_t minimum = 150;
    static constexpr std::size_t maximum = 4500;

    std::size_t columns() const { return columns_; }

    void observe(double seconds) {
        if (!(seconds > 0)) return;
        const bool slow = seconds > .021;
        slow_ += slow;
        slow_streak_ = slow ? slow_streak_+1 : 0;
        ++frames_;
        if (slow_streak_ >= 3 || (frames_ >= 24 && slow_ >= 6)) {
            columns_ = std::max(minimum, columns_ * 4/5);
        } else if (frames_ >= 45) {
            if (slow_ <= 2) columns_ = std::min(maximum, columns_ + 360);
        } else {
            return;
        }
        frames_ = slow_ = slow_streak_ = 0;
    }

private:
    std::size_t columns_{1600};
    int frames_{};
    int slow_{};
    int slow_streak_{};
};

}  // namespace hc
