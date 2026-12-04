#include "topology.hpp"

#include <algorithm>
#include <unordered_set>

namespace hc {
namespace {

double dot(const Vec& lhs, const Vec& rhs) {
    return -lhs[0] * rhs[0] + lhs[1] * rhs[1] + lhs[2] * rhs[2];
}

template<class Scalar>
Tile linear_combination(const Tile& lhs, const Scalar& l, const Tile& rhs, const Scalar& r) {
    Tile result;
    for (int i = 0; i < 3; ++i) result[i] = lhs[i] * l + rhs[i] * r;
    return result;
}

Quad metric(const Tile& lhs, const Tile& rhs) {
    const Quad scale{-3, 2};
    return (lhs[1] * rhs[1] + lhs[2] * rhs[2]) * scale - lhs[0] * rhs[0];
}

bool tile_less(const Tile& lhs, const Tile& rhs) {
    for (int axis = 0; axis < 3; ++axis) {
        if (lhs[axis].a != rhs[axis].a) return lhs[axis].a < rhs[axis].a;
        if (lhs[axis].b != rhs[axis].b) return lhs[axis].b < rhs[axis].b;
    }
    return false;
}

}  // namespace

Vec transform_point(const Matrix& matrix, const Vec& point) {
    Vec result{};
    for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < 3; ++col) result[row] += matrix[row][col] * point[col];
    }
    return result;
}

Matrix compose(const Matrix& outer, const Matrix& inner) {
    Matrix result{};
    for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < 3; ++col) {
            for (int k = 0; k < 3; ++k) result[row][col] += outer[row][k] * inner[k][col];
        }
    }
    return result;
}

Matrix inverse(const Matrix& matrix) {
    Matrix result{};
    for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < 3; ++col) {
            result[row][col] = matrix[col][row] * ((row == 0) == (col == 0) ? 1.0 : -1.0);
        }
    }
    return result;
}

Matrix boost(double right, double forward) {
    const double distance = std::hypot(right, forward);
    if (distance < 1e-12) return identity;
    const double x = right / distance;
    const double z = forward / distance;
    const double c = std::cosh(distance);
    const double s = std::sinh(distance);
    return {{{c, s*x, s*z}, {s*x, 1+(c-1)*x*x, (c-1)*x*z},
             {s*z, (c-1)*x*z, 1+(c-1)*z*z}}};
}

Matrix yaw(double radians) {
    const double c = std::cos(radians);
    const double s = std::sin(radians);
    return {{{1, 0, 0}, {0, c, s}, {0, -s, c}}};
}

Matrix orthonormalize(const Matrix& matrix) {
    Vec p{matrix[0][0], matrix[1][0], matrix[2][0]};
    Vec r{matrix[0][1], matrix[1][1], matrix[2][1]};
    Vec f{matrix[0][2], matrix[1][2], matrix[2][2]};
    const double length = std::sqrt(-dot(p, p));
    for (auto& v : p) v /= length;
    const double rp = dot(r, p);
    for (int i = 0; i < 3; ++i) r[i] += rp*p[i];
    const double rl = std::sqrt(dot(r, r));
    for (auto& v : r) v /= rl;
    const double fp = dot(f, p);
    const double fr = dot(f, r);
    for (int i = 0; i < 3; ++i) f[i] += fp*p[i] - fr*r[i];
    const double fl = std::sqrt(dot(f, f));
    for (auto& v : f) v /= fl;
    return {{{p[0], r[0], f[0]}, {p[1], r[1], f[1]}, {p[2], r[2], f[2]}}};
}

Vec square_point(double u, double v) {
    const double x = half_width * (2*u - 1);
    const double z = half_width * (2*v - 1);
    const double t = 1 / std::sqrt(1 - x*x - z*z);
    return {t, x*t, z*t};
}

const Matrix& mirror(int face) {
    static const auto mirrors = [] {
        std::array<Matrix, 4> results{};
        const double s = std::sqrt(phi*phi - 1);
        for (int i = 0; i < 4; ++i) {
            const int axis = 1 + i/2;
            const double direction = i%2 == 0 ? 1 : -1;
            results[i] = identity;
            results[i][0][0] = phi;
            results[i][0][axis] = -direction*s;
            results[i][axis][0] = direction*s;
            results[i][axis][axis] = -phi;
        }
        return results;
    }();
    return mirrors[face];
}

int outside_face(const Vec& point) {
    const int axis = std::abs(point[1]) >= std::abs(point[2]) ? 1 : 2;
    if (std::abs(point[axis]) <= half_width*point[0] + 1e-12) return -1;
    return 2*(axis - 1) + (point[axis] < 0 ? 1 : 0);
}

Quad operator+(const Quad& lhs, const Quad& rhs) {
    return {lhs.a + rhs.a, lhs.b + rhs.b};
}
Quad operator-(const Quad& lhs, const Quad& rhs) {
    return {lhs.a - rhs.a, lhs.b - rhs.b};
}
Quad operator*(const Quad& lhs, const Quad& rhs) {
    const mpz_class product = lhs.b*rhs.b;
    return {lhs.a*rhs.a + product, lhs.a*rhs.b + lhs.b*rhs.a + product};
}

int sign(const Quad& value) {
    const mpz_class rational = 2*value.a + value.b;
    const int sign_r = mpz_sgn(rational.get_mpz_t());
    const int sign_b = mpz_sgn(value.b.get_mpz_t());
    if (sign_r == 0) return sign_b;
    if (sign_b == 0 || sign_r == sign_b) return sign_r;
    return rational*rational > 5*value.b*value.b ? sign_r : sign_b;
}

std::uint64_t mix(std::uint64_t value) {
    value = (value ^ (value >> 30)) * 0xbf58476d1ce4e5b9ULL;
    value = (value ^ (value >> 27)) * 0x94d049bb133111ebULL;
    return value ^ (value >> 31);
}

std::uint64_t TileHash::operator()(const Tile& tile) const {
    std::uint64_t hash = 0x73bcd10ef6a91852ULL;
    for (const auto& coordinate : tile) {
        for (const auto* number : {&coordinate.a, &coordinate.b}) {
            const auto integer = number->get_mpz_t();
            const auto limbs = mpz_size(integer);
            hash = mix(hash ^ (static_cast<std::uint64_t>(mpz_sgn(integer)+1) << 61));
            // Hash base-2^32 digits so 32- and 64-bit GMP builds generate the same world.
            for (std::size_t i = 0; i < limbs; ++i) {
                const std::uint64_t limb = mpz_getlimbn(integer, static_cast<mp_size_t>(i));
                hash = mix(hash ^ (limb & 0xffffffffULL));
                if constexpr (GMP_NUMB_BITS == 64) {
                    if (i + 1 != limbs || limb >> 32) hash = mix(hash ^ (limb >> 32));
                }
            }
        }
    }
    return hash;
}

Frame Frame::across(int face) const {
    const bool x_side = face < 2;
    const long direction = face%2 == 0 ? 1 : -1;
    const Tile& axis = x_side ? x : z;
    Frame result = *this;
    result.center = linear_combination(center, Quad{0, 1}, axis, Quad{direction, direction});
    (x_side ? result.x : result.z) =
        linear_combination(center, Quad{direction, -direction}, axis, Quad{0, -1});
    return result;
}

Tile Frame::transform(const Tile& point) const {
    Tile result;
    for (int i = 0; i < 3; ++i) {
        result[i] = center[i]*point[0] + x[i]*point[1] + z[i]*point[2];
    }
    return result;
}

bool valid_frame(const Frame& frame) {
    const auto& [p, x, z] = frame;
    return sign(p[0]) > 0 && metric(p, p) == Quad{-1, 0}
        && metric(x, x) == Quad{-3, 2} && metric(z, z) == Quad{-3, 2}
        && metric(p, x) == Quad{} && metric(p, z) == Quad{} && metric(x, z) == Quad{};
}

Frame parent(const Frame& frame) {
    Frame best = frame;
    for (int face = 0; face < 4; ++face) {
        Frame next = frame.across(face);
        const int comparison = sign(next.center[0] - best.center[0]);
        if (comparison < 0 || (comparison == 0 && best.center != frame.center
            && tile_less(next.center, best.center))) {
            best = std::move(next);
        }
    }
    return best;
}

std::vector<NearbyTile> neighborhood(const Frame& origin, int radius) {
    std::vector<NearbyTile> result{{origin, identity, 0}};
    std::unordered_set<Tile, TileHash> seen{origin.center};
    for (std::size_t i = 0; i < result.size(); ++i) {
        const auto current = result[i];
        if (current.steps == radius) continue;
        for (int face = 0; face < 4; ++face) {
            auto next = current.frame.across(face);
            if (seen.insert(next.center).second) {
                result.push_back({std::move(next), compose(current.local, mirror(face)), current.steps + 1});
            }
        }
    }
    return result;
}

}  // namespace hc
