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

// Lift each point of the horizontal hyperboloid along a perpendicular H³
// geodesic. The stored height is the vertical hyperboloid coordinate. A boost
// along that geodesic brings the eye to the origin before Klein projection.
inline ViewPoint project_for_camera(const Vec& point, double relative_height, double eye_altitude = 0) {
    const double eye_y = eye_altitude*edge_length;
    const double eye_time = std::hypot(1.0, eye_y);
    const double delta = relative_height*edge_length;
    const double vertex_y = eye_y+delta;
    const double vertex_time = std::hypot(1.0, vertex_y);
    // Rationalize the signed difference when the two large terms have the same sign.
    const double difference = eye_y*vertex_y > 0
        ? delta*(vertex_y+eye_y)/(eye_time*vertex_y+eye_y*vertex_time)
        : eye_time*vertex_y-eye_y*vertex_time;
    const double radial = (point[1]*point[1]+point[2]*point[2])/(point[0]+1);
    const double time = std::hypot(1.0, difference)/vertex_time+eye_time*radial;
    const double scale = 1/(time*edge_length);
    return {scale*point[1], scale*(difference/vertex_time-eye_y*radial), scale*point[2]};
}

class CameraRay {
public:
    CameraRay(double pitch, double eye_altitude = 0)
        : forward_(std::cos(pitch)), rise_(std::sin(pitch)), eye_y_(eye_altitude*edge_length),
          eye_time_(std::hypot(1.0, eye_y_)), vertical_speed_(eye_time_*rise_) {}

    // The parameter is tanh of half the optical distance in curvature units.
    // The horizontal tiling measures face crossings in tanh of base-plane distance.
    double face_parameter(double tangent) const {
        if (forward_ <= tolerance) return infinity;
        const double a = forward_-tangent*eye_y_*rise_;
        const double b = tangent*eye_time_;
        if (a <= b) return infinity;
        return b/(a+std::sqrt((a-b)*(a+b)));
    }

    double layer_parameter(double relative_layer, int step, double start) const {
        const double delta = relative_layer*edge_length;
        const double quadratic = 2*eye_y_+delta;
        const double linear = 2*vertical_speed_;
        double earliest = infinity;
        const auto consider = [&](double parameter) {
            if (parameter < start-tolerance || parameter >= 1) return;
            if (step*(2*quadratic*parameter+linear) <= tolerance) return;
            earliest = std::min(earliest, std::max(start, parameter));
        };
        if (std::abs(quadratic) < tolerance) {
            if (std::abs(linear) > tolerance) consider(delta/linear);
        } else {
            const double discriminant = linear*linear+4*quadratic*delta;
            if (discriminant > 0) {
                const double root = -.5*(linear+std::copysign(std::sqrt(discriminant), linear));
                consider(root/quadratic);
                consider(-delta/root);
            }
        }
        return earliest;
    }

    double world_distance(double parameter) const {
        const double rest = 1-parameter;
        const double time = eye_time_*rest*rest+2*parameter*(eye_time_+eye_y_*rise_);
        const double horizontal = 2*parameter*forward_/time;
        const double vertical = 2*parameter*(eye_y_*parameter+vertical_speed_)/(rest*(1+parameter));
        return horizontal < 1 ? std::hypot(std::atanh(horizontal), vertical)/edge_length : infinity;
    }

    bool can_return_to_eye_height(double parameter) const {
        return eye_y_*(eye_y_*parameter+vertical_speed_) < 0 && eye_y_*(eye_y_+vertical_speed_) > 0;
    }

private:
    static constexpr double infinity = std::numeric_limits<double>::infinity();
    static constexpr double tolerance = 1e-12;
    double forward_;
    double rise_;
    double eye_y_;
    double eye_time_;
    double vertical_speed_;
};

}  // namespace hc
