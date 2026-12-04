#include "save.hpp"
#include "render_distance.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <numbers>
#include <stdexcept>
#include <unordered_set>

namespace {

using namespace hc;

void check(bool condition, const char* name) {
    if (!condition) throw std::runtime_error(name);
}

Frame around_corner(Frame tile) {
    for (int i = 0; i < 5; ++i) tile = tile.across(i%2 == 0 ? 0 : 2);
    return tile;
}

Frame straight(int count) {
    Frame result;
    for (int i = 0; i < count; ++i) result = result.across(i%2);
    return result;
}

void topology() {
    const Frame root;
    const auto corner = square_point(1, 1);
    std::unordered_set<Tile, TileHash> incident{root.center};
    auto tile = root;
    auto basis = identity;
    for (int i = 0; i < 5; ++i) {
        const int direction = i%2 == 0 ? 0 : 2;
        tile = tile.across(direction);
        basis = compose(basis, mirror(direction));
        const auto shared = transform_point(basis, corner);
        check(std::abs(shared[0]-corner[0]) < 1e-10, "All five squares share the same geometric vertex");
        check(valid_frame(tile), "Reflection preserves the exact product-plane frame");
        const bool inserted = incident.insert(tile.center).second;
        check(inserted == (i < 4), "Exactly five unique squares meet at a corner");
    }
    check(tile.center == root.center, "Five face crossings close the loop");
    check(tile != root, "Exact identity is independent of route orientation");
    for (int face = 0; face < 4; ++face) check(root.across(face).across(face) == root,
        "Every face has a reciprocal neighbor");

    const auto far = straight(500);
    check(valid_frame(far) && far.center != root.center, "Far tile identity remains exact");
    check(mpz_sizeinbase(far.center[0].a.get_mpz_t(), 2) > 400, "Far addresses exceed machine precision");
    check(around_corner(far).center == far.center, "Five-tile loop closes after a long journey");
    check(parent(far).center == parent(around_corner(far)).center, "Parent is independent of approach");
    const auto map = neighborhood(root, 5);
    const auto unique = std::ranges::count_if(map, [&](const auto& n) { return n.frame.center == root.center; });
    check(unique == 1 && map.size() > 70 && map.size() < 300, "Local streaming graph is deduplicated");
}

void camera_projection() {
    constexpr double step = 1e-5;
    const double level_compression = radial_height_blend(0);
    for (const double r : {0.0, .5, 1.5, 3.0, 6.0, 8.0}) {
        const Vec origin{1, 0, 0};
        const auto frame = boost(0, r);
        const auto point = transform_point(frame, origin);
        const auto center = project_for_camera(point, -projection_pivot, level_compression);
        const auto sideways = project_for_camera(transform_point(frame, {std::cosh(step*edge_length),
            std::sinh(step*edge_length), 0}), -projection_pivot, level_compression);
        const auto forward = project_for_camera(transform_point(boost(0, r+step*edge_length), origin),
            -projection_pivot, level_compression);
        const auto higher = project_for_camera(point, -projection_pivot+step, level_compression);
        const double width = sideways.x-center.x;
        check(width > 0 && std::abs((forward.forward-center.forward)/width-1) < 2e-5,
            "Equal world lengths have equal local width and depth scale");
        check(std::abs((higher.y-center.y)/width-1) < 2e-5,
            "The same distance scale applies to block height");
    }

    const auto floor_at = [level_compression](double r) {
        const auto point = project_for_camera({std::cosh(r), 0, std::sinh(r)}, -eye_height, level_compression);
        return point.y/point.forward;
    };
    const double old_floor_spacing = eye_height*edge_length*(1/std::sinh(2.0)-1/std::sinh(3.0));
    check(floor_at(3)-floor_at(2) > 0 && floor_at(3)-floor_at(2) < old_floor_spacing,
        "The change also shortens depth edges after the perspective divide");

    const auto floor_aspect = [&](double r, double drop, double pitch, double compression) {
        const double delta = step*edge_length;
        const auto screen = [&](const Vec& point) {
            const auto view = project_for_camera(point, -drop, compression);
            const double depth = std::cos(pitch)*view.forward + std::sin(pitch)*view.y;
            return std::array{view.x/depth, (std::cos(pitch)*view.y-std::sin(pitch)*view.forward)/depth};
        };
        const auto center = screen({std::cosh(r), 0, std::sinh(r)});
        const auto side = screen(transform_point(boost(0, r), {std::cosh(delta), std::sinh(delta), 0}));
        const auto ahead = screen({std::cosh(r+delta), 0, std::sinh(r+delta)});
        return std::abs((ahead[1]-center[1])/(side[0]-center[0]));
    };
    constexpr double tower_pitch = -1.246;
    const double neighbor_far_edge = 3*std::atanh(half_width);
    const double tower_aspect = floor_aspect(neighbor_far_edge, eye_height+1, tower_pitch,
        radial_height_blend(tower_pitch));
    check(tower_aspect > .85 && tower_aspect < 1.05,
        "A lower block beside the tower keeps its proportions through the perspective divide");
    constexpr double oblique = -35*std::numbers::pi/180;
    const double oblique_aspect = floor_aspect(neighbor_far_edge, eye_height+1, oblique,
        radial_height_blend(oblique));
    check(oblique_aspect > .85 && oblique_aspect < 1.35,
        "An intermediate pitch also limits depth stretching");
    for (const double drop : {eye_height, eye_height+1, eye_height+4}) {
        constexpr double overhead = -std::numbers::pi/2;
        for (const double r : {.5, 1.5, 2.8}) {
            check(std::abs(floor_aspect(r, drop, overhead, radial_height_blend(overhead))-1) < 1e-4,
                "Looking straight down preserves local top-face proportions at any height");
        }
    }

    for (const double pitch : {-1.54, -.7, -.1, 0.0, .7, 1.54}) {
        const CameraRay ray(pitch);
        const double compression = radial_height_blend(pitch);
        for (const double r : {.025, .5, 1.1, 2.3, 4.0, 6.5}) {
            const double t = ray.face_parameter(std::tanh(r));
            const double height = ray.height(t);
            const auto screen = project_for_camera({std::cosh(r), 0, std::sinh(r)}, height, compression);
            check(std::abs(ray.horizontal_distance(t)*edge_length-r) < 1e-9,
                "The optical ray uses the same horizontal distance as rendering");
            check(std::abs(std::cos(pitch)*screen.y-std::sin(pitch)*screen.forward) < 1e-9,
                "Crosshair picking matches the rendered center ray");
            const int step_direction = ray.height(t+1e-7) > height ? 1 : -1;
            check(std::abs(ray.layer_parameter(height, step_direction, t-.000001)-t) < 1e-8,
                "The picker inverts a vertical block boundary");
        }
    }

    const CameraRay turning(-.1);
    const double descending = turning.layer_parameter(-.016, -1, 0);
    const double ascending = turning.layer_parameter(-.016, 1, descending);
    check(std::isfinite(descending) && std::isfinite(ascending) && ascending > descending
        && std::abs(turning.height(descending)+.016) < 1e-10
        && std::abs(turning.height(ascending)+.016) < 1e-10,
        "A shallow downward ray can meet the same plane twice without repeating a crossing");

    Game game(531);
    game.player.feet = {100, 0};
    game.player.view = identity;
    game.player.pitch = 0;
    const auto third = Frame{}.across(2).across(3).across(2);
    game.world.set(third, 101, Material::stone);
    game.world.set(third, 102, Material::wood);
    const auto hit = game.target();
    check(hit && hit->tile.center == third.center && hit->layer == 102 && hit->material == Material::wood,
        "The world picker selects the block under the new projection");
}

void render_distance() {
    ViewBudget budget;
    const auto initial = budget.columns();
    for (int frame = 0; frame < 44; ++frame) budget.observe(.011);
    check(budget.columns() == initial, "Distance ignores isolated fast frames");
    budget.observe(.011);
    check(budget.columns() > initial, "Sustained fast rendering extends the view");
    const auto extended = budget.columns();
    for (int frame = 0; frame < 2; ++frame) budget.observe(.032);
    check(budget.columns() == extended, "A brief timing spike keeps the view stable");
    budget.observe(.032);
    check(budget.columns() < extended, "A slow frame streak promptly reduces distance");

    const auto ahead = transform_point(boost(0, 6), {1, 0, 0});
    const auto behind = transform_point(boost(0, -6), {1, 0, 0});
    const auto side = transform_point(boost(6, 0), {1, 0, 0});
    const ViewCone cone(0, 1.6);
    check(cone.intersects(ahead, -2, 1), "A distant column in front stays visible");
    check(!cone.intersects(behind, -2, 1), "A column behind the player is culled");
    check(!cone.intersects(side, -2, 1), "A column outside the horizontal field of view is culled");
    const ViewCone almost_down(-1.48, 1.6);
    check(almost_down.intersects({1, 0, 0}, -2, -1), "Looking down retains the floor under the player");

    const double slope = std::tan(half_vertical_fov);
    for (const auto& tile : neighborhood(Frame{}, 4)) {
        const auto center = transform_point(tile.local, {1, 0, 0});
        for (const double pitch : {-1.5, -.6, 0.0, .7, 1.5}) {
            const ViewCone tilted(pitch, 1.6);
            const double compression = radial_height_blend(pitch);
            for (const auto& uv : {std::array{0.0, 0.0}, std::array{1.0, 0.0},
                std::array{1.0, 1.0}, std::array{0.0, 1.0}}) {
                const auto point = transform_point(tile.local, square_point(uv[0], uv[1]));
                for (const double h : {-2.0, 1.0}) {
                    const auto view = project_for_camera(point, h, compression);
                    const double depth = std::cos(pitch)*view.forward + std::sin(pitch)*view.y;
                    const double up = std::cos(pitch)*view.y - std::sin(pitch)*view.forward;
                    if (depth > near_plane && std::abs(up) < slope*depth && std::abs(view.x) < 1.6*slope*depth) {
                        check(tilted.intersects(center, -2, 1), "A tile with a visible corner is never culled");
                    }
                }
            }
        }
    }
}

void world() {
    const Frame origin;
    const Frame alternate = around_corner(origin.across(1));
    const Frame direct = origin.across(1);
    World first(539589);
    World second(539589);
    check(slab_of(-17) == -2 && slab_of(-16) == -1 && slab_of(-1) == -1 && slab_of(16) == 1,
        "Signed layers use floor-divided slab ownership");
    for (auto y = -30; y < 34; ++y) {
        check(first.get(direct, y) == second.get(alternate, y),
            "Decoration and materials are independent of approach and generation order");
    }
    check(first.chunk_owner(direct) == first.chunk_owner(alternate), "Paths share the same chunk ownership");
    const auto far = straight(500);
    check(first.chunk_owner(far) == second.chunk_owner(around_corner(far)), "Remote ownership is canonical");
    for (const auto& nearby : neighborhood(origin, 5)) {
        const auto owner = first.chunk_owner(nearby.frame);
        const auto family = neighborhood(nearby.frame, chunk_tree_levels-1);
        check(std::ranges::any_of(family, [&](const auto& tile) { return tile.frame.center == owner; }),
            "Every column is at most two parent edges from its chunk landmark");
    }

    first.set(direct, -80000000, Material::air);
    first.set(direct, 80000000, Material::planks);
    const auto original = first.get(direct, 80000001);
    first.set(direct, 80000001, Material::planks);
    first.set(direct, 80000001, original);
    check(!first.edits().contains({direct.center, 80000001}), "Restoring generated material removes its edit");
    for (int i = 0; i < 800; ++i) first.get(origin, 10000+i*16);
    check(first.resident_chunks() <= 768, "Vertical travel has bounded resident chunks");
    check(first.get(alternate, -80000000) == Material::air, "Negative edits survive eviction");
    check(first.get(alternate, 80000000) == Material::planks, "Positive edits survive eviction");

    int tree_columns{};
    for (const auto& tile : neighborhood(origin, 4)) {
        check(first.get(tile.frame, ground_layer) == Material::grass, "Every column has the same ground height");
        for (auto y = ground_layer-1; y >= ground_layer-40; --y) {
            check(solid(first.get(tile.frame, y)), "Underground is solid without generated caves");
        }
        const auto above = first.get(tile.frame, ground_layer+1);
        tree_columns += above == Material::wood || above == Material::pine_wood || above == Material::jungle_wood;
    }
    check(tree_columns > 0, "A flat ground plane still supports trees");
    second.set(alternate, -1, Material::air);
    second.set(alternate, 16, Material::planks);
    std::array<Material, 43> bulk{};
    second.read_column(direct, -22, bulk);
    for (int i = 0; i < static_cast<int>(bulk.size()); ++i) {
        check(bulk[i] == second.get(alternate, i-22), "Bulk meshing reads include edits across slab seams");
    }
}

void crafting() {
    Inventory inventory;
    inventory.grid[4] = {Material::wood, 2};
    check(inventory.result() == Stack{Material::planks, 4}, "Hand recipe permits offsets");
    check(inventory.craft() && inventory.cursor == Stack{Material::planks, 4}, "Output consumes one input");
    check(inventory.grid[4] == Stack{Material::wood, 1}, "Unconsumed logs remain");
    check(inventory.close(), "Closing returns cursor and inputs");
    for (int i : {0, 1, 3, 4}) inventory.grid[i] = {Material::planks, 1};
    check(inventory.result() == Stack{Material::crafting_table, 1}, "Four planks make a crafting table");
    inventory.grid = {};
    inventory.station = Station::table;
    for (int i : {0, 1, 2}) inventory.grid[i] = {Material::stone, 1};
    for (int i : {4, 7}) inventory.grid[i] = {Material::sticks, 1};
    check(inventory.result() == Stack{Material::stone_tool, 1}, "Three-by-three pickaxe recipe");
    inventory.grid[8] = {Material::stone, 1};
    check(!inventory.result().count, "Extra items invalidate a shaped recipe");
    inventory.grid = {};
    inventory.station = Station::furnace;
    inventory.grid[0] = {Material::iron_ore, 2};
    inventory.grid[1] = {Material::coal_ore, 1};
    check(inventory.craft() && inventory.cursor == Stack{Material::iron_bar, 1}, "Furnace consumes ore and coal");
    check(inventory.grid[0].count == 1 && !inventory.grid[1].count, "Furnace consumes one of each input");
    inventory.slots.fill({Material::stone, 64});
    const auto slots = inventory.slots;
    check(!inventory.close() && inventory.slots == slots && inventory.cursor.count == 1,
        "Closing a full inventory is transactional");
}

void play() {
    Game game(11);
    game.player.tile = Frame{};
    game.player.feet = {100, 0};
    game.player.view = identity;
    game.player.pitch = 0;
    for (auto& tile : neighborhood(Frame{}, 4)) game.world.set(tile.frame, 99, Material::stone);
    const Frame root;
    const auto forward = root.across(2);
    const auto beyond = forward.across(3);
    game.world.set(beyond, 101, Material::wood);
    auto hit = game.target();
    check(hit && hit->tile.center == beyond.center && hit->adjacent.center == forward.center,
        "Center ray crosses the same two horizontal faces as visible geometry");
    check(game.mine(*hit) && game.world.get(beyond, 101) == Material::air, "Mine removes the targeted block");
    check(game.inventory.held() == Stack{Material::wood, 1}, "Mine gives the material to the inventory");
    game.world.set(beyond, 101, Material::stone);
    hit = game.target();
    check(hit && game.use(*hit) && game.world.get(forward, 101) == Material::wood,
        "Place selects the adjacent air cube");
    game.inventory.add({Material::stone, 1});
    hit = game.target();
    check(hit && !game.use(*hit) && game.world.get(root, 101) == Material::air,
        "Placing a block into the body is rejected");
    for (int i = 0; i < 60; ++i) game.tick({0, 1}, 1.0/120);
    check(game.player.tile.center == root.center && !game.intersects(game.player),
        "Swept body stops at a side wall");
    const auto lower = game.player.feet.layer;
    game.tick({0, 0, true}, 1.0/120);
    check(std::abs(game.player.vertical_speed+gravity/120-std::sqrt(108.0)) < 1e-9,
        "Jump uses Hypercraft's launch speed and gravity");
    double apex{};
    for (int i = 0; i < 100; ++i) {
        game.tick({}, 1.0/120);
        apex = std::max(apex, game.player.feet.relative_to(lower));
    }
    check(std::abs(apex-1.5) < .01, "Apex reaches 1.5 blocks at the native timestep");
    check(game.player.grounded && game.player.feet.layer == lower, "Player returns to the same ordinary layer");

    game.world.set(forward, 101, Material::air);
    game.world.set(beyond, 101, Material::air);
    for (int i = 0; i < 72; ++i) game.tick({0, 1}, 1.0/120);
    check(game.player.tile.center != root.center && game.player.feet.layer == lower, "Horizontal crossing keeps one vertical grid");
    check(outside_face({game.player.view[0][0], game.player.view[1][0], game.player.view[2][0]}) < 0,
        "Continuous pose stays inside its rebased tile");
}

void wall_slide() {
    Game game(12);
    const Frame root;
    const auto wall = root.across(0);
    for (int y = ground_layer+1; y <= ground_layer+3; ++y) game.world.set(wall, y, Material::stone);
    game.player.view = compose(boost(.19, -.23), yaw(.65));
    const auto start = game.player.view[2][0];
    for (int step = 0; step < 13; ++step) game.tick({0, 1}, 1.0/120);
    check(game.player.tile.center == root.center && !game.intersects(game.player),
        "Walking forward at an angle does not penetrate a wall");
    check(game.player.view[2][0]-start > .29, "Walking forward at an angle slides along the wall");
    const auto x = game.player.view[1][0]/game.player.view[0][0];
    check(x > .17 && x < .30, "Slide removes the normal component while keeping sideways motion");
}

void saves() {
    const auto folder = std::filesystem::temp_directory_path()
        / ("hyperbolicraft-test-" + std::to_string(std::filesystem::file_time_type::clock::now().time_since_epoch().count()));
    const auto path = folder/"world.hcraft";
    {
        const WorldLock lock(path);
        bool failed{};
        try { const WorldLock competing(path); } catch (const std::system_error&) { failed = true; }
        check(failed, "A second player process cannot acquire the same world");
    }
    const WorldLock lock(path);
    Game game(31);
    game.player.tile = straight(90);
    game.player.feet = {107410, .2345};
    game.world.set(game.player.tile, 107410, Material::crafting_table);
    game.inventory.slots[3] = {Material::iron_tool, 1, 103};
    game.inventory.selected = 3;
    game.inventory_open = true;
    game.inventory.grid[1] = {Material::pine_wood, 2};
    save_game(path, game);
    auto loaded = load_game(path, 9999);
    check(loaded.world.seed() == 31 && loaded.player.tile == game.player.tile
        && loaded.player.feet.fraction == game.player.feet.fraction && loaded.player.feet.layer == 107410,
        "Exact horizontal frame and large vertical position survive round trip");
    check(loaded.world.get(around_corner(game.player.tile), 107410) == Material::crafting_table,
        "Persistent edit remains reachable through a different path");
    check(loaded.inventory.slots == game.inventory.slots
        && loaded.inventory.grid == game.inventory.grid && loaded.inventory_open, "Inventory survives round trip");
    std::ofstream(path, std::ios::app) << "unexpected";
    bool rejected{};
    try { static_cast<void>(load_game(path, 1)); } catch (const std::runtime_error&) { rejected = true; }
    check(rejected, "Corrupt saves are rejected");

    const auto legacy_path = folder/"legacy.hcraft";
    Game legacy(31);
    legacy.player.feet = {ground_layer-14, .2};
    legacy.world.set(legacy.player.tile, ground_layer+4, Material::planks);
    save_game(legacy_path, legacy);
    std::ifstream current(legacy_path);
    std::string fixture{std::istreambuf_iterator<char>(current), {}};
    current.close();
    fixture[fixture.find(' ')+1] = '1';
    std::ofstream(legacy_path, std::ios::trunc) << fixture;
    auto converted = load_game(legacy_path, 0);
    check(converted.player.feet.layer >= ground_layer+1 && !converted.intersects(converted.player),
        "An old cave save lifts a buried player clear of the flat ground");
    check(converted.world.get(legacy.player.tile, ground_layer+4) == Material::planks,
        "Flattening an old save preserves edits");
    std::filesystem::remove_all(folder);
}

}  // namespace

int main() {
    try {
        topology();
        camera_projection();
        render_distance();
        world();
        crafting();
        play();
        wall_slide();
        saves();
        std::cout << "Topology, terrain, crafting, collision, targeting and persistence passed.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
