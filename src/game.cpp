#include "game.hpp"
#include "projection.hpp"

#include <algorithm>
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

double lorentz_dot(const Vec& a, const Vec& b) {
    return -a[0]*b[0] + a[1]*b[1] + a[2]*b[2];
}

Vec side_normal(int side) {
    const double scale = 1/std::sqrt(1-half_width*half_width);
    Vec normal{half_width*scale, 0, 0};
    normal[1+side/2] = (side%2 == 0 ? 1 : -1)*scale;
    return normal;
}

Vec tangent_normal(const Vec& point, Vec normal) {
    const double along = lorentz_dot(point, normal);
    for (int i = 0; i < 3; ++i) normal[i] += along*point[i];
    const double length = std::sqrt(lorentz_dot(normal, normal));
    for (auto& coordinate : normal) coordinate /= length;
    return normal;
}

// A circular footprint can touch the square's interior, a finite geodesic
// edge, or a vertex. Return the outward tangent at the player's center.
std::optional<Vec> square_contact(const Vec& point) {
    const double scale = 1/std::sqrt(1-half_width*half_width);
    const double threshold = std::sinh(player_radius*edge_length);
    int nearest = 0;
    for (int side = 0; side < 4; ++side) {
        if (face_value(point, side)*scale >= threshold) return std::nullopt;
        if (face_value(point, side) > face_value(point, nearest)) nearest = side;
    }
    if (outside_face(point) < 0) return tangent_normal(point, side_normal(nearest));

    for (int side = 0; side < 4; ++side) {
        const double separation = face_value(point, side)*scale;
        if (separation <= 0) continue;
        Vec projected = point;
        const auto normal = side_normal(side);
        for (int i = 0; i < 3; ++i) projected[i] -= separation*normal[i];
        if (outside_face(projected) < 0) return tangent_normal(point, normal);
    }
    static const std::array corners{square_point(0, 0), square_point(0, 1),
        square_point(1, 0), square_point(1, 1)};
    double minimum = std::cosh(player_radius*edge_length);
    const Vec* closest = nullptr;
    for (const auto& corner : corners) {
        const double distance = -lorentz_dot(point, corner);
        if (distance < minimum) {
            minimum = distance;
            closest = &corner;
        }
    }
    if (!closest) return std::nullopt;

    // An exact vertex is already handled as part of the square's interior.
    return tangent_normal(point, {-(*closest)[0], -(*closest)[1], -(*closest)[2]});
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
    player.feet = {ground_layer+1, 0};
    player.view = yaw(0.28);
    player.pitch = -0.19;
    player.grounded = true;
}

void Game::look(double angle, double vertical) {
    player.view = orthonormalize(compose(player.view, yaw(angle)));
    player.pitch = std::clamp(player.pitch + vertical, -pitch_limit, pitch_limit);
}

std::optional<std::array<double, 2>> Game::collision(const Player& candidate) {
    struct Candidate {
        Frame frame;
        Matrix local;
    };
    std::vector<Candidate> footprint{{candidate.tile, candidate.view}};
    const auto bottom = candidate.feet.shifted(0.00001).layer;
    const auto top = candidate.feet.shifted(body_height-0.00001).layer;
    const double threshold = std::sinh(player_radius*edge_length)*std::sqrt(1-half_width*half_width);
    for (std::size_t i = 0; i < footprint.size(); ++i) {
        const auto current = footprint[i];
        const auto point = column(current.local, 0);
        const auto contact = square_contact(point);
        if (!contact) continue;
        for (auto layer = bottom; layer <= top; ++layer) {
            if (solid(world.get(current.frame, layer))) {
                return std::array{lorentz_dot(*contact, column(current.local, 1)),
                    lorentz_dot(*contact, column(current.local, 2))};
            }
        }

        for (int face = 0; face < 4; ++face) {
            if (face_value(point, face) <= -threshold) continue;
            auto neighbor = current.frame.across(face);
            if (std::ranges::none_of(footprint, [&](const auto& item) { return item.frame.center == neighbor.center; })) {
                footprint.push_back({std::move(neighbor), compose(mirror(face), current.local)});
            }
        }
    }
    return std::nullopt;
}

bool Game::intersects(const Player& candidate) {
    return collision(candidate).has_value();
}

bool Game::supported(const Player& candidate) {
    auto below = candidate;
    below.feet = below.feet.shifted(-0.002);
    return intersects(below);
}

void Game::move_horizontally(double right, double forward, bool stay_supported) {
    for (int contact_index = 0; contact_index < 3; ++contact_index) {
        if (std::hypot(right, forward) < 1e-7) return;
        auto candidate = displaced(player, right, forward);
        auto contact = collision(candidate);
        if (!contact && (!stay_supported || supported(candidate))) {
            player = std::move(candidate);
            return;
        }

        // Walk to the impact first. Parallel transport keeps the candidate's
        // tangent axes aligned with the player's axes along this motion.
        double clear = 0;
        double blocked = 1;
        auto accepted = player;
        for (int step = 0; step < 8; ++step) {
            const double fraction = (clear+blocked)*0.5;
            candidate = displaced(player, right*fraction, forward*fraction);
            const auto hit = collision(candidate);
            if (hit || (stay_supported && !supported(candidate))) {
                blocked = fraction;
                contact = hit;
            } else {
                clear = fraction;
                accepted = std::move(candidate);
            }
        }
        player = std::move(accepted);
        if (!contact) return;
        right *= 1-clear;
        forward *= 1-clear;
        const auto [n_right, n_forward] = *contact;
        const double into_wall = right*n_right + forward*n_forward;
        if (into_wall >= 0) return;
        right -= into_wall*n_right;
        forward -= into_wall*n_forward;
    }
}

void Game::tick(Move move, double seconds) {
    player.sneaking = move.sneak;
    const auto chest = player.feet.shifted(0.85);
    const bool swimming = world.get(player.tile, chest.layer) == Material::water;
    const double magnitude = std::max(1.0, std::hypot(move.right, move.forward));
    const double walk_speed = move.sneak ? 4.4*0.35 : (move.sprint ? 6.1 : 4.4);
    const double speed = (swimming ? 2.9 : walk_speed)*seconds/magnitude;
    move_horizontally(move.right*speed, move.forward*speed,
        move.sneak && player.grounded && !move.jump && !swimming && supported(player));

    if (move.jump && player.grounded && !swimming) {
        player.vertical_speed = std::sqrt(2*gravity*jump_height);
        player.grounded = false;
    }
    if (player.grounded && (!swimming || !move.jump)) {
        if (supported(player)) return;
        player.grounded = false;
    }

    const double initial_speed = player.vertical_speed;
    if (swimming) {
        player.grounded = false;
        const double drift = move.jump ? 3.4 : -1.15;
        player.vertical_speed = std::lerp(player.vertical_speed, drift, std::min(1.0, 8.0*seconds));
    } else {
        player.vertical_speed = std::max(-36.0, player.vertical_speed-gravity*seconds);
    }
    const double shift = 0.5*(initial_speed+player.vertical_speed)*seconds;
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
    if (player.grounded) {
        const auto boundary = player.feet.shifted(0.00003);
        if (boundary.fraction < 0.00006) player.feet = {boundary.layer, 0};
    }
    player.vertical_speed = 0;
}

std::optional<Hit> Game::target(double max_reach) {
    auto tile = player.tile;
    const Height eye = player.feet.shifted(player.camera_height());
    std::int64_t layer = eye.layer;
    Vec origin = column(player.view, 0);
    Vec direction = column(player.view, 2);
    const CameraRay ray(player.pitch);
    double start = 0;
    for (int steps = 0; steps < 80; ++steps) {
        const double lower = static_cast<double>(layer-eye.layer) - eye.fraction;
        const double down = ray.layer_parameter(lower, -1, start);
        const double up = ray.layer_parameter(lower+1, 1, start);
        const int rise = up < down ? 1 : -1;
        double end = std::min(up, down);
        int crossed = -1;
        for (int side = 0; side < 4; ++side) {
            const double rate = face_value(direction, side);
            if (rate <= 1e-10) continue;
            const double tangent = -face_value(origin, side)/rate;
            if (tangent < -1e-10 || tangent >= 1) continue;
            const double t = ray.face_parameter(std::max(0.0, tangent));
            if (t+1e-9 >= start && t < end-1e-9) {
                end = t;
                crossed = side;
            }
        }
        if (!std::isfinite(end)) return std::nullopt;
        const double distance = std::hypot(ray.horizontal_distance(end), ray.height(end));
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
                && square_contact(transform_point(inverse(nearby.local), column(player.view, 0)))) return false;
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
