#pragma once

#include "topology.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace hc {

struct ViewPoint {
    double x;
    double y;
    double forward;
};

// The tangent vector at the eye whose geodesic reaches this point. The
// product geometry leaves the vertical component in ordinary block units.
inline ViewPoint project_for_camera(const Vec& point, double relative_height) {
    const double radius = std::hypot(point[1], point[2]);
    const double scale = (radius > 0 ? std::asinh(radius)/radius : 1) / edge_length;
    return {scale*point[1], relative_height, scale*point[2]};
}

class CameraRay {
public:
    explicit CameraRay(double pitch)
        : rise_(std::sin(pitch)), radial_rate_(edge_length*std::cos(pitch)) {}

    // The parameter is actual distance along the unit-speed world ray.
    // The tiling intersection is initially measured in tanh(distance).
    double face_parameter(double tanh_distance) const {
        if (radial_rate_ <= tolerance) return infinity;
        return std::atanh(tanh_distance)/radial_rate_;
    }

    double layer_parameter(double relative_layer, int step, double start) const {
        if (step*rise_ <= tolerance) return infinity;
        const double parameter = relative_layer/rise_;
        return parameter < start-tolerance ? infinity : std::max(start, parameter);
    }

private:
    static constexpr double infinity = std::numeric_limits<double>::infinity();
    static constexpr double tolerance = 1e-9;
    double rise_;
    double radial_rate_;
};

}  // namespace hc
