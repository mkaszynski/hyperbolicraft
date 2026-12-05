#pragma once

#include "topology.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace hc {

// Match the camera's local scale in all three directions near eye level.
// The scaling plane is just below the eye so changing depth also changes
// visible foreshortening after the perspective divide.
inline constexpr double projection_pivot = .32;

struct ViewPoint {
    double x;
    double y;
    double forward;
};

inline ViewPoint project_for_camera(const Vec& point, double relative_height) {
    const double scale = 2 / (1 + point[0]);
    return {scale*point[1]/edge_length,
        scale*(relative_height+projection_pivot)-projection_pivot,
        scale*point[2]/edge_length};
}

class CameraRay {
public:
    explicit CameraRay(double pitch)
        : rise_(std::sin(pitch)), radial_rate_(.5*edge_length*std::cos(pitch)) {}

    // A horizontal face crossing is measured first in tanh(horizontal distance).
    double face_parameter(double tanh_distance) const {
        return tanh_distance / (radial_rate_*(1 + std::sqrt((1-tanh_distance)*(1+tanh_distance))));
    }

    double horizontal_distance(double parameter) const {
        return 2*std::atanh(radial_rate_*parameter)/edge_length;
    }

    double height(double parameter) const {
        const double radial = radial_rate_*parameter;
        return (rise_*parameter + projection_pivot*radial*radial) / ((1-radial)*(1+radial));
    }

    double layer_parameter(double relative_layer, int step, double start) const {
        const double curvature = (projection_pivot+relative_layer)*radial_rate_*radial_rate_;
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
            if (std::abs(rise_) > 1e-12) consider(relative_layer/rise_);
        } else {
            const double discriminant = rise_*rise_ + 4*curvature*relative_layer;
            if (discriminant > 0) {
                const double q = -.5*(rise_ + std::copysign(std::sqrt(discriminant), rise_));
                consider(q/curvature);
                consider(-relative_layer/q);
            }
        }
        return earliest;
    }

private:
    double rise_;
    double radial_rate_;
};

}  // namespace hc
