#pragma once

#include "topology.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace hc {

// Match the camera's local scale in all three directions near eye level.
// The scaling plane is just below the eye so changing depth also changes
// visible foreshortening after the perspective divide.
inline constexpr double projection_pivot = .32;
inline constexpr double unscaled_height = 1.5;
inline constexpr double height_transition = .35;
inline constexpr double steep_height_reduction = .85;

inline double radial_height_blend(double pitch) {
    constexpr double level = 15 * std::numbers::pi/180.0;
    constexpr double overhead = 50 * std::numbers::pi/180.0;
    const double tilt = std::clamp((std::abs(pitch)-level)/(overhead-level), 0.0, 1.0);
    // A steep view sees constant-height surfaces through the conformal disk.
    // At eye level, match the horizontal scale to the vertical scale.
    return 1 - tilt*tilt*(3-2*tilt);
}

struct ViewPoint {
    double x;
    double y;
    double forward;
};

// Keep nearby heights linear. Reduce the vertical scale gradually farther
// from the eye to keep the ground in view when looking down from a height.
// This term depends only on height, so every top face is still level in view.
inline double optical_height(double height, double compression) {
    const double excess = std::max(0.0, std::abs(height)-unscaled_height);
    const double reduction = steep_height_reduction*(1-compression)*excess
        * (excess/(height_transition+excess));
    return height - std::copysign(reduction, height);
}

inline ViewPoint project_for_camera(const Vec& point, double relative_height, double compression) {
    const double scale = 2 / (1 + point[0]);
    const double height = optical_height(relative_height, compression);
    return {scale*point[1]/edge_length,
        height - compression*(1-scale)*(height+projection_pivot),
        scale*point[2]/edge_length};
}

class CameraRay {
public:
    explicit CameraRay(double pitch)
        : rise_(std::sin(pitch)), radial_rate_(.5*edge_length*std::cos(pitch)),
          compression_(radial_height_blend(pitch)) {}

    // A horizontal face crossing is measured first in tanh(horizontal distance).
    double face_parameter(double tanh_distance) const {
        return tanh_distance / (radial_rate_*(1 + std::sqrt((1-tanh_distance)*(1+tanh_distance))));
    }

    double horizontal_distance(double parameter) const {
        return 2*std::atanh(radial_rate_*parameter)/edge_length;
    }

    double height(double parameter) const {
        const double radial = radial_rate_*parameter;
        const double radial_squared = radial*radial;
        const double scale = (1-radial)*(1+radial) + (1-compression_)*radial_squared;
        const double height = (rise_*parameter + projection_pivot*compression_*radial_squared) / scale;
        const double excess = std::abs(height)-unscaled_height;
        if (excess <= 0 || compression_ == 1) return height;
        // Inverting the height curve gives a quadratic with one positive root.
        const double slope = 1 - steep_height_reduction*(1-compression_);
        const double linear = height_transition-excess;
        const double root = std::hypot(linear, 2*std::sqrt(slope*height_transition*excess));
        const double distance = linear >= 0 ? 2*height_transition*excess/(root+linear) : (root-linear)/(2*slope);
        return std::copysign(unscaled_height+distance, height);
    }

    double layer_parameter(double relative_layer, int step, double start) const {
        const double layer = optical_height(relative_layer, compression_);
        const double curvature = (projection_pivot+layer)*compression_*radial_rate_*radial_rate_;
        double earliest = std::numeric_limits<double>::infinity();
        const auto consider = [&](double parameter) {
            constexpr double tolerance = 1e-9;
            if (parameter < start-tolerance || radial_rate_*parameter >= 1) return;
            // The quadratic's derivative has the same sign as the ray's
            // vertical derivative at the intersection. A tangent is not a crossing.
            if (step*(rise_+2*curvature*parameter) <= tolerance) return;
            earliest = std::min(earliest, std::max(start, parameter));
        };

        if (std::abs(curvature) < 1e-12) {
            if (std::abs(rise_) > 1e-12) consider(layer/rise_);
        } else {
            const double discriminant = rise_*rise_ + 4*curvature*layer;
            if (discriminant > 0) {
                const double q = -.5*(rise_ + std::copysign(std::sqrt(discriminant), rise_));
                consider(q/curvature);
                consider(-layer/q);
            }
        }
        return earliest;
    }

private:
    double rise_;
    double radial_rate_;
    double compression_;
};

}  // namespace hc
