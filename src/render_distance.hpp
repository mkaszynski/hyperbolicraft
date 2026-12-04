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
    ViewCone(double pitch, double aspect, double margin = 1.0) : compression_(radial_height_blend(pitch)) {
        const double c = std::cos(pitch);
        const double s = std::sin(pitch);
        const double vertical = margin*std::tan(half_vertical_fov);
        const double horizontal = vertical*aspect;
        planes_ = {{{0, c, s, near_plane}, {1, horizontal*c, horizontal*s, 0},
            {-1, horizontal*c, horizontal*s, 0}, {0, vertical*c-s, vertical*s+c, 0},
            {0, vertical*c+s, vertical*s-c, 0}}};
        for (auto& plane : planes_) {
            plane.x /= edge_length;
            plane.z /= edge_length;
            // Divide the clip inequality by the positive disk scale. At a
            // fixed height the result is linear in hyperboloid coordinates.
            plane.time = -.5*(compression_*projection_pivot*plane.y+plane.offset);
            plane.time_per_height = .5*(1-compression_)*plane.y;
            plane.spatial_squared = plane.x*plane.x + plane.z*plane.z;
        }
    }

    bool intersects(const Vec& center, double bottom, double top) const {
        // A bounding hyperbolic disk encloses the square. On the hyperboloid
        // its support is bounded even for a plane with a time coefficient.
        static const double radius_cosine = square_point(0, 0)[0];
        static const double radius_sine = std::sqrt(radius_cosine*radius_cosine - 1);
        const double low = optical_height(bottom, compression_);
        const double high = optical_height(top, compression_);
        for (const auto& plane : planes_) {
            const double height = plane.y >= 0 ? high : low;
            const double time = plane.time + plane.time_per_height*height;
            const double normal_squared = plane.spatial_squared - time*time;
            const double projection = plane.x*center[1] + plane.z*center[2] + time*center[0];
            const double tangent = std::sqrt(std::max(0.0, normal_squared + projection*projection));
            double support = radius_cosine*projection + radius_sine*tangent;
            if (projection < 0 && normal_squared < 0 && radius_cosine*tangent < -radius_sine*projection) {
                support = -std::sqrt(-normal_squared);
            }
            if (support + plane.y*height < plane.offset + time) return false;
        }
        return true;
    }

private:
    struct Plane {
        double x, z, y, offset;
        double time{};
        double time_per_height{};
        double spatial_squared{};
    };
    std::array<Plane, 5> planes_{};
    double compression_;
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
