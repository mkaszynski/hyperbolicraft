#include "game.hpp"

#include <algorithm>
#include <limits>
#include <numbers>
#include <vector>

namespace hc {
namespace {

constexpr double player_radius = 0.23;

Vec column(const Matrix& matrix, int index) {
    return {matrix[0][index], matrix[1][index], matrix[2][index]};
}

double face_value(const Vec& point, int side) {
    const double direction = side%2 == 0 ? 1 : -1;
    return direction*point[1+side/2] - half_width*point[0];
}

Player displaced(Player player, double x, double z) {
    player.view = compose(player.view, boost(x*edge_length, z*edge_length));
    for (int crossing = 0; crossing < 8; ++crossing) {
        const int direction = outside_face(column(player.view, 0));
        if (direction < 0) break;
        player.tile = player.tile.across(direction);
        player.view = compose(mirror(direction), player.view);
    }
    player.view = orthonormalize(player.view);
    return player;
}

// Distance to a convex square comes from its interior, a projected point on
// a finite geodesic edge, or a vertex. Test those features in that order.
bool touches_square(const Vec& point) {
    if (outside_face(point) < 0) return true;
    const double scale = 1/std::sqrt(1-half_width*half_width);
    const double threshold = std::sinh(player_radius*edge_length);
    for (int side = 0; side < 4; ++side) {
        const double distance = face_value(point, side)*scale;
        if (distance >= threshold) return false;
    }
    for (int side = 0; side < 4; ++side) {
        const double distance = face_value(point, side)*scale;
        if (distance <= 0) continue;
        Vec projected = point;
        projected[0] -= distance*half_width*scale;
        projected[1+side/2] -= distance*scale*(side%2 == 0 ? 1 : -1);
        if (outside_face(projected) < 0) return true;
    }
    static const std::array corners{square_point(0, 0), square_point(0, 1),
        square_point(1, 0), square_point(1, 1)};
    const auto limit = std::cosh(player_radius*edge_length);
    for (const auto& corner : corners) {
        const double negative_dot = point[0]*corner[0] - point[1]*corner[1] - point[2]*corner[2];
        if (negative_dot < limit) return true;
    }
    return false;
}

}  // namespace

Height Height::shifted(double blocks) const {
    const double sum = fraction + blocks;
    const double below = std::floor(sum);
    return {layer + static_cast<std::int64_t>(below), sum - below};
}

double Height::relative_to(std::int64_t origin) const {
    return static_cast<double>(layer-origin) + fraction;
}

Game::Game(std::uint64_t seed) : world(seed) {
    int best_ground = std::numeric_limits<int>::min();
    for (const auto& spot : neighborhood(Frame{}, 2)) {
        const auto top = world.surface(spot.frame);
        if (world.get(spot.frame, top+1) != Material::air || world.get(spot.frame, top+2) != Material::air) continue;
        int quality = -spot.steps;
        for (int face = 0; face < 4; ++face) {
            const auto next = spot.frame.across(face);
            const auto height_delta = std::abs(world.surface(next)-top);
            if (height_delta <= 1) quality += 4;
            else if (height_delta > 3) quality -= 3;
        }
        if (quality > best_ground) {
            best_ground = quality;
            player.tile = spot.frame;
            player.feet = {top+1, 0};
        }
    }
    if (best_ground == std::numeric_limits<int>::min()) {
        auto top = std::max<std::int64_t>(world.surface(player.tile), 8);
        while (solid(world.get(player.tile, top+1)) || solid(world.get(player.tile, top+2))) ++top;
        player.feet = {top+1, 0};
    }

    player.pitch = -0.22;
    double best_view = -1;
    double heading = 0;
    for (int direction = 0; direction < 8; ++direction) {
        const double angle = 0.18 + direction*std::numbers::pi/4;
        player.view = yaw(angle);
        const auto hit = target();
        const double score = hit ? hit->distance : 4.3;
        if (score > best_view) {
            best_view = score;
            heading = angle;
        }
    }
    player.view = yaw(heading);
}

void Game::look(double angle, double vertical) {
    player.view = orthonormalize(compose(player.view, yaw(angle)));
    player.pitch = std::clamp(player.pitch + vertical, -1.54, 1.54);
}

bool Game::intersects(const Player& candidate) {
    struct Candidate {
        Frame frame;
        Vec point;
    };
    std::vector<Candidate> footprint{{candidate.tile, column(candidate.view, 0)}};
    const auto bottom = candidate.feet.shifted(0.00001).layer;
    const auto top = candidate.feet.shifted(body_height-0.00001).layer;
    for (std::size_t i = 0; i < footprint.size(); ++i) {
        const auto current = footprint[i];
        if (!touches_square(current.point)) continue;
        for (auto layer = bottom; layer <= top; ++layer) {
            if (solid(world.get(current.frame, layer))) return true;
        }

        const double threshold = std::sinh(player_radius*edge_length)*std::sqrt(1-half_width*half_width);
        for (int face = 0; face < 4; ++face) {
            if (face_value(current.point, face) <= -threshold) continue;
            auto neighbor = current.frame.across(face);
            if (std::ranges::none_of(footprint, [&](const auto& item) { return item.frame.center == neighbor.center; })) {
                footprint.push_back({std::move(neighbor), transform_point(mirror(face), current.point)});
            }
        }
    }
    return false;
}

void Game::tick(Move move, double seconds) {
    const auto chest = player.feet.shifted(0.85);
    const bool swimming = world.get(player.tile, chest.layer) == Material::water;
    const double magnitude = std::max(1.0, std::hypot(move.right, move.forward));
    const double walk_speed = move.sprint ? 6.1 : 4.4;
    const double speed = (swimming ? 2.9 : walk_speed)*seconds/magnitude;
    if (move.right != 0 || move.forward != 0) {
        auto candidate = displaced(player, move.right*speed, move.forward*speed);
        if (!intersects(candidate)) {
            player = std::move(candidate);
        } else {
            if (move.right != 0) {
                candidate = displaced(player, move.right*speed, 0);
                if (!intersects(candidate)) player = std::move(candidate);
            }
            if (move.forward != 0) {
                candidate = displaced(player, 0, move.forward*speed);
                if (!intersects(candidate)) player = std::move(candidate);
            }
        }
    }

    if (move.jump && player.grounded && !swimming) {
        player.vertical_speed = 7.1;
        player.grounded = false;
    }
    if (player.grounded && (!swimming || !move.jump)) {
        auto support = player;
        support.feet = support.feet.shifted(-0.002);
        if (intersects(support)) return;
        player.grounded = false;
    }

    if (swimming) {
        player.grounded = false;
        const double drift = move.jump ? 3.4 : -1.15;
        player.vertical_speed = std::lerp(player.vertical_speed, drift, std::min(1.0, 8.0*seconds));
    } else {
        player.vertical_speed = std::max(-36.0, player.vertical_speed-24.0*seconds);
    }
    const double shift = player.vertical_speed*seconds;
    auto candidate = player;
    candidate.feet = player.feet.shifted(shift);
    if (!intersects(candidate)) {
        player.feet = candidate.feet;
        return;
    }

    double near = 0;
    double far = 1;
    for (int i = 0; i < 13; ++i) {
        const double fraction = (near+far)/2;
        candidate.feet = player.feet.shifted(shift*fraction);
        (intersects(candidate) ? far : near) = fraction;
    }
    player.feet = player.feet.shifted(shift*near);
    player.grounded = shift < 0;
    player.vertical_speed = 0;
}

std::optional<Hit> Game::target(double max_reach) {
    auto tile = player.tile;
    const Height eye = player.feet.shifted(eye_height);
    std::int64_t layer = eye.layer;
    Vec origin = column(player.view, 0);
    Vec direction = column(player.view, 2);
    const double horizontal_rate = std::cos(player.pitch)*edge_length;
    const double vertical_rate = std::sin(player.pitch);
    const int rise = vertical_rate > 0 ? 1 : -1;
    double start = 0;
    for (int steps = 0; steps < 80; ++steps) {
        double end = std::numeric_limits<double>::infinity();
        int crossed = -1;
        if (std::abs(vertical_rate) > 1e-10) {
            end = (static_cast<double>(layer-eye.layer) + (rise > 0 ? 1 : 0) - eye.fraction)/vertical_rate;
        }
        for (int side = 0; side < 4; ++side) {
            const double rate = face_value(direction, side);
            if (rate <= 1e-10) continue;
            const double tangent = -face_value(origin, side)/rate;
            if (tangent < -1e-10 || tangent >= 1) continue;
            const double t = std::max(0.0, tangent)/(std::sqrt(1-tangent*tangent)*horizontal_rate);
            if (t+1e-9 >= start && t < end-1e-9) {
                end = t;
                crossed = side;
            }
        }
        if (!std::isfinite(end)) return std::nullopt;
        const double distance = std::hypot(std::asinh(end*horizontal_rate)/edge_length, end*vertical_rate);
        if (distance > max_reach) return std::nullopt;

        const auto previous_tile = tile;
        const auto previous_layer = layer;
        if (crossed >= 0) {
            tile = tile.across(crossed);
            origin = transform_point(mirror(crossed), origin);
            direction = transform_point(mirror(crossed), direction);
        } else {
            layer += rise;
        }
        start = end;
        const auto material = world.get(tile, layer);
        if (material != Material::air && material != Material::water) {
            const int face = crossed >= 0 ? crossed : (rise > 0 ? 4 : 5);
            return Hit{tile, previous_tile, layer, previous_layer, face, material, distance};
        }
    }
    return std::nullopt;
}

bool Game::mine(const Hit& hit) {
    auto material = world.get(hit.tile, hit.layer);
    if (material == Material::air || material == Material::water || material != hit.material) return false;
    if (!inventory.add({material, 1})) return false;
    world.set(hit.tile, hit.layer, Material::air);
    auto& held = inventory.held();
    const int maximum = durability(held.item);
    if (maximum && ++held.wear == maximum) held = {};
    return true;
}

bool Game::use(const Hit& hit) {
    const auto material = world.get(hit.tile, hit.layer);
    if (material == Material::crafting_table || material == Material::furnace) {
        if (inventory.station == Station::hand && inventory.close()) {
            inventory.station = material == Material::furnace ? Station::furnace : Station::table;
            inventory_open = true;
            return true;
        }
        return false;
    }
    auto& held = inventory.held();
    const auto previous = world.get(hit.adjacent, hit.adjacent_layer);
    if (!held.count || !placeable(held.item) || (previous != Material::air && previous != Material::water)) return false;
    if (solid(held.item)) {
        // Probe a staged edit without committing a rejected placement to the save.
        const auto reachable = neighborhood(player.tile, 2);
        for (const auto& nearby : reachable) {
            if (nearby.frame.center != hit.adjacent.center) continue;
            const auto bottom = player.feet.shifted(0.00001).layer;
            const auto top = player.feet.shifted(body_height-0.00001).layer;
            if (hit.adjacent_layer >= bottom && hit.adjacent_layer <= top
                && touches_square(transform_point(inverse(nearby.local), column(player.view, 0)))) return false;
        }
    }
    world.set(hit.adjacent, hit.adjacent_layer, held.item);
    if (!--held.count) held = {};
    return true;
}

double Game::mining_seconds(Material material) const {
    const bool hard = material == Material::stone
        || (material >= Material::tin_ore && material <= Material::coal_ore);
    const auto tool = inventory.held().item;
    const double speed = durability(tool) ? 2.0 + 0.6*(static_cast<int>(tool)-static_cast<int>(Material::wood_tool)) : 1;
    return (hard ? 1.4 : 0.38)/(hard ? speed : 1);
}

}  // namespace hc
