#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <unordered_set>

#ifdef __EMSCRIPTEN__
#include <boost/multiprecision/cpp_int.hpp>
#else
#include <gmpxx.h>
#endif
#include <vector>

namespace hc {

inline const double phi = (1.0 + std::sqrt(5.0)) / 2.0;
inline const double half_width = std::sqrt(2.0 * phi - 3.0);
inline const double edge_length = 2.0 * std::acosh(1.0 / (std::sqrt(2.0) * std::sin(std::acos(-1.0) / 5.0)));

using Vec = std::array<double, 3>;
using Matrix = std::array<Vec, 3>;
inline constexpr Matrix identity{{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};

Vec transform_point(const Matrix& matrix, const Vec& point);
Matrix compose(const Matrix& outer, const Matrix& inner);
Matrix inverse(const Matrix& matrix);
Matrix boost(double right, double forward);
Matrix yaw(double radians);
Matrix orthonormalize(const Matrix& matrix);
Vec square_point(double u, double v);
const Matrix& mirror(int face);
int outside_face(const Vec& point);

#ifdef __EMSCRIPTEN__
using Integer = boost::multiprecision::number<boost::multiprecision::cpp_int_backend<>, boost::multiprecision::et_off>;
#else
using Integer = mpz_class;
#endif

struct Quad {
    Integer a;
    Integer b;
    bool operator==(const Quad&) const = default;
};

Quad operator+(const Quad& lhs, const Quad& rhs);
Quad operator-(const Quad& lhs, const Quad& rhs);
Quad operator*(const Quad& lhs, const Quad& rhs);
int sign(const Quad& value);

using Tile = std::array<Quad, 3>;

struct TileHash {
    std::uint64_t operator()(const Tile& tile) const;
};

struct Frame {
    Tile center{{{1, 0}, {}, {}}};
    Tile x{{{}, {1, 0}, {}}};
    Tile z{{{}, {}, {1, 0}}};
    bool operator==(const Frame&) const = default;

    Frame across(int face) const;
    Tile transform(const Tile& point) const;
};

bool valid_frame(const Frame& frame);
Frame parent(const Frame& frame);

struct NearbyTile {
    Frame frame;
    Matrix local;
    int steps;
};

class Neighborhood {
public:
    explicit Neighborhood(const Frame& origin);
    void advance(int radius, std::size_t sources);
    bool ready(int radius) const;
    const std::vector<NearbyTile>& tiles() const { return tiles_; }
    std::vector<NearbyTile> take_tiles() { return std::move(tiles_); }

private:
    std::vector<NearbyTile> tiles_;
    std::unordered_set<Tile, TileHash> seen_;
    std::size_t next_{};
};

std::vector<NearbyTile> neighborhood(const Frame& origin, int radius);

std::uint64_t mix(std::uint64_t value);

}  // namespace hc
