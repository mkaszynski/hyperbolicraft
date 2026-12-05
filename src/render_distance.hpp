#pragma once

#include "projection.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <numbers>

namespace hc {

inline constexpr double half_vertical_fov = 32.5 * std::numbers::pi / 180.0;
inline constexpr double near_plane = .035;
// Leave room for single-precision vertices near the unit Klein sphere.
inline const double far_plane = 1.001/edge_length;
inline constexpr double depth_distance = 64;

struct ViewCone {
    ViewCone(double pitch, double aspect, double eye_altitude = 0, double margin = 1.0)
        : eye_y_(eye_altitude*edge_length), eye_time_(std::hypot(1.0, eye_y_)) {
        const double c = std::cos(pitch);
        const double s = std::sin(pitch);
        const double vertical = margin*std::tan(half_vertical_fov);
        const double horizontal = vertical*aspect;
        planes_ = {{{1, horizontal*c, horizontal*s}, {-1, horizontal*c, horizontal*s},
            {0, vertical*c-s, vertical*s+c}, {0, vertical*c+s, vertical*s-c}}};
        for (auto& plane : planes_) {
            plane.time = -plane.y*eye_y_;
            plane.normal_squared = plane.x*plane.x + plane.z*plane.z - plane.time*plane.time;
        }
    }

    bool intersects(const Vec& center, double bottom, double top) const {
        static const double radius_cosine = square_point(0, 0)[0];
        static const double radius_sine = std::sqrt(radius_cosine*radius_cosine-1);
        const double low_y = eye_y_+bottom*edge_length;
        const double high_y = eye_y_+top*edge_length;
        const double low = low_y/std::hypot(1.0, low_y);
        const double high = high_y/std::hypot(1.0, high_y);
        // Positive radial scaling cancels from the side planes. Bound the
        // horizontal linear term over the disk containing the tile.
        for (const auto& plane : planes_) {
            const double height = plane.y >= 0 ? high : low;
            const double projection = plane.x*center[1] + plane.z*center[2] + plane.time*center[0];
            const double tangent = std::sqrt(std::max(0.0, projection*projection+plane.normal_squared));
            double support = radius_cosine*projection + radius_sine*tangent;
            if (plane.normal_squared < 0 && projection < 0 && radius_cosine*tangent < -radius_sine*projection) {
                support = -std::sqrt(-plane.normal_squared);
            }
            if (support + plane.y*height*eye_time_ < -(1+std::abs(support))*1e-12) return false;
        }
        return true;
    }

private:
    struct Plane {
        double x, z, y;
        double time{};
        double normal_squared{};
    };
    std::array<Plane, 4> planes_{};
    double eye_y_;
    double eye_time_;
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
