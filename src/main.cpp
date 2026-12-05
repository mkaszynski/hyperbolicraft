#include "render.hpp"
#include "render_distance.hpp"
#include "save.hpp"

#include <SDL_ttf.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string_view>

namespace hc {
namespace {

using Clock = std::chrono::steady_clock;
using Seconds = std::chrono::duration<double>;

std::filesystem::path default_world() {
    const std::filesystem::path legacy = "worlds/main.hcraft";
    if (std::filesystem::exists(legacy)) return legacy;
    if (const auto* data = std::getenv("XDG_DATA_HOME"); data && std::filesystem::path(data).is_absolute()) {
        return std::filesystem::path(data)/"hyperbolicraft"/legacy;
    }
    if (const auto* home = std::getenv("HOME"); home && *home) {
        return std::filesystem::path(home)/".local/share/hyperbolicraft"/legacy;
    }
    return legacy;
}

struct Options {
    std::uint64_t seed{539589};
    std::filesystem::path save{default_world()};
    std::filesystem::path smoke;
};

Options options(int argc, char** argv) {
    Options result;
    for (int i = 1; i < argc; ++i) {
        const std::string_view flag = argv[i];
        if (flag == "--help") {
            std::cout << "Hyperbolicraft [--seed INTEGER] [--world PATH] [--smoke DIRECTORY]\n";
            std::exit(0);
        }
        if (i+1 == argc) throw std::runtime_error("Missing argument for " + std::string(flag));
        const std::string_view value = argv[++i];
        if (flag == "--seed") {
            const auto [end, error] = std::from_chars(value.data(), value.data()+value.size(), result.seed);
            if (error != std::errc{} || end != value.data()+value.size()) {
                throw std::runtime_error("Seed must be an unsigned integer");
            }
        } else if (flag == "--world") {
            result.save = value;
        } else if (flag == "--smoke") {
            result.smoke = value;
        } else {
            throw std::runtime_error("Unknown option " + std::string(flag));
        }
    }
    return result;
}

std::filesystem::path assets() {
    const std::unique_ptr<char, decltype(&SDL_free)> base(SDL_GetBasePath(), SDL_free);
    if (!base) throw std::runtime_error(SDL_GetError());
    const auto directory = std::filesystem::path(base.get());
    for (const auto& path : {directory/"assets", directory/"../share/hyperbolicraft"}) {
        if (std::filesystem::exists(path/"grass.png")) return path;
    }
    throw std::runtime_error("Hyperbolicraft textures could not be found beside the executable");
}

struct Desktop {
    std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> window{nullptr, SDL_DestroyWindow};
    SDL_GLContext context{};

    bool init(bool test) {
        SDL_SetMainReady();
        if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) || TTF_Init()) return false;
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);
        SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
        SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
        window.reset(SDL_CreateWindow("Hyperbolicraft", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
            test ? 960 : 1280, test ? 600 : 760, SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI));
        if (!window) return false;
        SDL_SetWindowMinimumSize(window.get(), 800, 540);
        context = SDL_GL_CreateContext(window.get());
        if (!context) return false;
        SDL_GL_SetSwapInterval(test ? 0 : 1);
        return true;
    }

    ~Desktop() {
        if (context) SDL_GL_DeleteContext(context);
        window.reset();
        if (TTF_WasInit()) TTF_Quit();
        SDL_Quit();
    }
};

struct Controls {
    InputView view;
    bool running{true};
    bool left{};
    std::optional<Block> mining_block;
    Material mining_item{Material::air};
    double progress{};
};

void capture(const Game& game, const Controls& controls) {
    SDL_SetRelativeMouseMode(!game.inventory_open && !controls.view.paused ? SDL_TRUE : SDL_FALSE);
}

void toggle_inventory(Game& game, Controls& controls) {
    if (game.inventory_open && !game.inventory.close()) return;
    game.inventory_open = !game.inventory_open;
    controls.left = false;
    capture(game, controls);
}

void pointer(SDL_Window* window, Controls& controls, int x, int y) {
    int logical_width{}, logical_height{}, width{}, height{};
    SDL_GetWindowSize(window, &logical_width, &logical_height);
    SDL_GL_GetDrawableSize(window, &width, &height);
    controls.view.mouse_x = x*width/std::max(1, logical_width);
    controls.view.mouse_y = y*height/std::max(1, logical_height);
}

void click_inventory(Game& game, const Renderer& renderer, const Controls& controls, bool right) {
    const auto hit = renderer.slot_at(game.inventory, controls.view.mouse_x, controls.view.mouse_y);
    switch (hit.kind) {
    case SlotKind::storage: game.inventory.click(game.inventory.slots[hit.index], right); break;
    case SlotKind::crafting: game.inventory.click(game.inventory.grid[hit.index], right); break;
    case SlotKind::output: game.inventory.craft(); break;
    case SlotKind::none: break;
    }
}

void events(Game& game, SDL_Window* window, const Renderer& renderer, Controls& controls) {
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
        switch (event.type) {
        case SDL_QUIT: controls.running = false; break;
        case SDL_WINDOWEVENT:
            if (event.window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
                controls.left = false;
                if (!game.inventory_open) controls.view.paused = true;
                capture(game, controls);
            }
            break;
        case SDL_KEYDOWN:
            if (event.key.repeat) break;
            switch (const auto key = event.key.keysym.sym) {
            case SDLK_ESCAPE:
                if (game.inventory_open) toggle_inventory(game, controls);
                else {
                    controls.view.paused = !controls.view.paused;
                    controls.left = false;
                    capture(game, controls);
                }
                break;
            case SDLK_q:
                if (controls.view.paused) controls.running = false;
                break;
            case SDLK_t:
            case SDLK_e:
                if (!controls.view.paused) toggle_inventory(game, controls);
                break;
            case SDLK_F1: controls.view.show_help = !controls.view.show_help; break;
            case SDLK_F3: controls.view.diagnostics = !controls.view.diagnostics; break;
            default:
                if (key >= SDLK_1 && key <= SDLK_9) game.inventory.selected = key-SDLK_1;
                break;
            }
            break;
        case SDL_MOUSEMOTION:
            if (game.inventory_open) pointer(window, controls, event.motion.x, event.motion.y);
            else if (!controls.view.paused) game.look(event.motion.xrel*0.0025, -event.motion.yrel*0.0025);
            break;
        case SDL_MOUSEWHEEL:
            if (!game.inventory_open && !controls.view.paused) {
                const int next = (game.inventory.selected + 9 - (event.wheel.y % 9)) % 9;
                game.inventory.selected = next;
            }
            break;
        case SDL_MOUSEBUTTONDOWN:
            if (controls.view.paused) break;
            if (game.inventory_open) {
                pointer(window, controls, event.button.x, event.button.y);
                click_inventory(game, renderer, controls, event.button.button == SDL_BUTTON_RIGHT);
            } else if (event.button.button == SDL_BUTTON_LEFT) {
                controls.left = true;
                controls.progress = 0;
            } else if (event.button.button == SDL_BUTTON_RIGHT) {
                if (const auto target = game.target(); target && game.use(*target)) capture(game, controls);
            }
            break;
        case SDL_MOUSEBUTTONUP:
            if (event.button.button == SDL_BUTTON_LEFT) controls.left = false;
            break;
        default: break;
        }
    }
}

void mine(Game& game, Controls& controls, const std::optional<Hit>& target, double elapsed) {
    if (!controls.left || !target || game.inventory_open || controls.view.paused) {
        controls.mining_block.reset();
        controls.progress = 0;
    } else {
        const Block block{target->tile.center, target->layer};
        const auto item = game.inventory.held().item;
        if (controls.mining_block != block || controls.mining_item != item) {
            controls.progress = 0;
            controls.mining_block = block;
            controls.mining_item = item;
        }
        controls.progress += elapsed/game.mining_seconds(target->material);
        if (controls.progress >= 1) {
            game.mine(*target);
            controls.progress = 0;
        }
    }
    controls.view.mining = controls.progress;
}

void smoke(const Options& config, SDL_Window* window, Renderer& renderer) {
    std::filesystem::create_directories(config.smoke);
    Game game(config.seed);
    Controls controls;
    controls.view.show_help = true;
    const auto original_pitch = game.player.pitch;
    game.player.pitch = -1.54;
    const auto first_frame = Clock::now();
    renderer.draw(game, std::nullopt, controls.view);
    if (renderer.center_has_sky()) throw std::runtime_error("The ground did not render on the first frame");
    std::cout << "First local floor: " << Seconds(Clock::now()-first_frame).count() << " s.\n";
    game.player.pitch = original_pitch;
    for (int frame = 0; frame < 360; ++frame) {
        renderer.draw(game, game.target(), controls.view);
        SDL_GL_SwapWindow(window);
        // Check the full view independent of software-rendering load on CI.
        // The timed moving pass below uses the actual presentation times.
        renderer.observe_frame(1.0/60);
    }
    const auto settled = renderer.stats();
    if (settled.distance <= 4.8 || settled.face_steps <= 5 || settled.columns < 150) {
        throw std::runtime_error("The extended view did not load");
    }
    std::cout << "Extended view: " << settled.distance << " blocks with " << settled.columns
        << " drawn columns at up to " << settled.face_steps << " face crossings.\n";
    renderer.draw(game, game.target(), controls.view);
    renderer.screenshot(config.smoke/"terrain.png");
    SDL_GL_SwapWindow(window);

    for (int frame = 0; frame < 90; ++frame) {
        const auto start = Clock::now();
        renderer.draw(game, game.target(), controls.view);
        SDL_GL_SwapWindow(window);
        renderer.observe_frame(Seconds(Clock::now()-start).count());
    }
    const auto standing = game.player;
    std::vector<double> turning_times;
    std::vector<double> turning_distances;
    for (int frame = 0; frame < 140; ++frame) {
        const auto start = Clock::now();
        game.look(.017, 0);
        game.tick({.45, 1}, 1.0/120);
        renderer.draw(game, game.target(), controls.view);
        SDL_GL_SwapWindow(window);
        const auto elapsed = Seconds(Clock::now()-start).count();
        renderer.observe_frame(elapsed);
        turning_times.push_back(1000*elapsed);
        turning_distances.push_back(renderer.stats().distance);
    }
    std::ranges::sort(turning_times);
    std::ranges::sort(turning_distances);
    std::cout << "Turning and walking: p95 " << turning_times[132] << " ms, median distance "
        << turning_distances[70] << " blocks.\n";
    game.player = standing;
    renderer.draw(game, game.target(), controls.view);

    game.inventory.add({Material::wood, 2});
    game.inventory.add({Material::stone, 16});
    game.inventory.add({Material::planks, 4});
    SDL_Event event{};
    event.type = SDL_KEYDOWN;
    event.key.keysym.sym = SDLK_t;
    SDL_FlushEvents(SDL_FIRSTEVENT, SDL_LASTEVENT);
    SDL_PushEvent(&event);
    events(game, window, renderer, controls);
    if (!game.inventory_open) throw std::runtime_error("Inventory key did not open crafting");
    int logical_width{}, logical_height{}, width{}, height{};
    SDL_GetWindowSize(window, &logical_width, &logical_height);
    SDL_GL_GetDrawableSize(window, &width, &height);
    const auto click = [&](int x, int y) {
        SDL_Event mouse{};
        mouse.type = SDL_MOUSEBUTTONDOWN;
        mouse.button.button = SDL_BUTTON_LEFT;
        mouse.button.x = x*logical_width/width;
        mouse.button.y = y*logical_height/height;
        SDL_PushEvent(&mouse);
        events(game, window, renderer, controls);
    };
    const int left = (width-505)/2;
    const int top = (height-446)/2;
    click(left+50, top+390);
    click(left+51, top+73);
    if (game.inventory.result() != Stack{Material::planks, 4}) {
        throw std::runtime_error("A log placed through the crafting UI did not predict planks");
    }
    renderer.draw(game, std::nullopt, controls.view);
    renderer.screenshot(config.smoke/"crafting.png");
    click(left+247, top+91);
    if (game.inventory.cursor != Stack{Material::planks, 4}) throw std::runtime_error("Crafting UI output failed");
    SDL_PushEvent(&event);
    events(game, window, renderer, controls);
    if (game.inventory_open) throw std::runtime_error("Inventory key did not close crafting");

    game.player.pitch = -1.54;
    for (int i = 0; i < 60; ++i) game.tick({}, 1.0/120);
    const auto target = game.target();
    if (!target) throw std::runtime_error("Spawn ground could not be targeted");
    game.inventory.selected = 1;
    if (!game.mine(*target)) throw std::runtime_error("Spawn ground could not be mined");
    auto ground = game.target();
    if (!ground || !game.use(*ground)) throw std::runtime_error("Mined ground could not be replaced");
    if (game.world.get(target->tile, target->layer) != Material::stone) throw std::runtime_error("Placement went to the wrong block");
    const auto save = config.smoke/"smoke.hcraft";
    save_game(save, game);
    auto reloaded = load_game(save, 0);
    if (reloaded.world.get(target->tile, target->layer) != Material::stone
        || reloaded.inventory.slots != game.inventory.slots) throw std::runtime_error("Save/reload lost an edit or item");

    const auto first = game.player.tile;
    constexpr auto floor = ground_layer;
    constexpr std::array palette{Material::grass, Material::sand, Material::pine_planks, Material::stone};
    for (const auto& tile : neighborhood(first, 8)) {
        const auto material = palette[TileHash{}(tile.frame.center)%palette.size()];
        game.world.set(tile.frame, floor, material);
        for (int h = 1; h <= max_tree_height+2; ++h) {
            if (game.world.get(tile.frame, floor+h) != Material::air) game.world.set(tile.frame, floor+h, Material::air);
        }
    }
    game.player.feet = {floor+1, 0};
    game.player.view = boost(.23, .23);
    game.player.pitch = -1.54;
    game.player.grounded = true;
    controls.view.show_help = false;
    for (int frame = 0; frame < 40; ++frame) renderer.draw(game, std::nullopt, controls.view);
    if (renderer.center_has_sky()) throw std::runtime_error("Visible gap in the flat tiled floor");
    renderer.screenshot(config.smoke/"tiling.png");

    const auto traversal_start = game.player;
    game.player.view = identity;
    game.player.pitch = 0;
    const auto near_tile = first.across(2).across(3);
    const auto far_tile = near_tile.across(2);
    game.world.set(near_tile, floor+2, Material::stone);
    game.world.set(far_tile, floor+2, Material::wood);
    const auto check_depth = [&](const Frame& tile, std::int64_t layer, double optical_depth) {
        const auto hit = game.target();
        if (!hit || hit->tile.center != tile.center || hit->layer != layer) {
            throw std::runtime_error("The crosshair picked a different block than the depth fixture expected");
        }
        for (int frame = 0; frame < 16; ++frame) renderer.draw(game, std::nullopt, controls.view);
        if (std::abs(renderer.depth_at(0, 0)*depth_distance-optical_depth) > .07) {
            throw std::runtime_error("Rendered depth at the crosshair disagreed with picking");
        }
    };
    const auto face_depth = [](int face_crossings) {
        const double r = (2*face_crossings-1)*std::atanh(half_width);
        return r/edge_length;
    };
    check_depth(near_tile, floor+2, face_depth(2));
    game.world.set(near_tile, floor+2, Material::air);
    check_depth(far_tile, floor+2, face_depth(3));
    renderer.screenshot(config.smoke/"projection-depth.png");
    game.world.set(far_tile, floor+2, Material::air);
    game.player = traversal_start;

    const auto started = Clock::now();
    std::vector<double> timings;
    timings.reserve(110);
    for (int frame = 0; frame < 110; ++frame) {
        const auto start = Clock::now();
        game.tick({0, 1}, 1.0/120);
        renderer.draw(game, std::nullopt, controls.view);
        SDL_GL_SwapWindow(window);
        const auto elapsed = Seconds(Clock::now()-start).count();
        timings.push_back(1000*elapsed);
        renderer.observe_frame(elapsed);
    }
    renderer.draw(game, std::nullopt, controls.view);
    if (game.player.tile.center == first.center || game.player.feet.layer != floor+1
        || renderer.center_has_sky()) throw std::runtime_error("Floor disappeared during streamed travel");
    std::cout << "Rendered terrain and exercised crafting, depth, targeting, mining, placement, reload, and tiled-floor travel.\n";
    std::ranges::sort(timings);
    std::cout << "Rendered traversal: " << Seconds(Clock::now()-started).count()
        << " s for 110 frames, p95 " << timings[104] << " ms.\n";

    // A short tower with a lower block sharing one of its faces.
    for (int layer = 1; layer <= 4; ++layer) game.world.set(first, floor+layer, Material::stone);
    const auto attached = first.across(2);
    game.world.set(attached, floor+3, Material::planks);
    game.player.tile = first;
    game.player.feet = {floor+5, 0};
    constexpr double overlook = .49;
    game.player.view = boost(0, overlook);
    const double r = 2*std::atanh(half_width)-std::atanh(.5*half_width)-overlook;
    const auto top_point = project_for_camera({std::cosh(r), 0, std::sinh(r)}, -eye_height-1,
        game.player.optical_altitude());
    game.player.pitch = std::atan2(top_point.y, top_point.forward);
    const double optical_depth = std::atanh(edge_length*std::hypot(top_point.y, top_point.forward))/edge_length;
    check_depth(attached, floor+3, optical_depth);
    renderer.screenshot(config.smoke/"tower.png");
    // The same point on the top face follows rigid camera rotation off-center.
    constexpr double tilt = .48;
    game.player.pitch += tilt;
    renderer.draw(game, std::nullopt, controls.view);
    const double screen_y = -std::tan(tilt)/std::tan(half_vertical_fov);
    if (std::abs(renderer.depth_at(0, screen_y)*depth_distance-optical_depth) > .07) {
        throw std::runtime_error("Pitch changed the rendered height of the tower fixture");
    }
    renderer.screenshot(config.smoke/"tower-tilted.png");
    game.player.pitch -= tilt;
    const auto hit = game.target();
    game.inventory.held() = {Material::stone, 1};
    if (!hit || !game.use(*hit) || game.world.get(attached, floor+4) != Material::stone
        || game.inventory.held().count != 0) {
        throw std::runtime_error("Placing on the curved view's top face went to the wrong layer");
    }

    game.player.feet = {floor+11, 0};
    game.player.view = identity;
    game.player.pitch = -pitch_limit;
    for (int frame = 0; frame < 24; ++frame) renderer.draw(game, std::nullopt, controls.view);
    const auto high_top = project_for_camera({1, 0, 0}, -eye_height-6, game.player.optical_altitude());
    const double high_depth = std::atanh(-high_top.y*edge_length)/edge_length;
    if (std::abs(renderer.depth_at(0, 0)*depth_distance-high_depth) > .07) {
        throw std::runtime_error("The overlapping tower layers lost depth ordering from above");
    }
    for (int layer = 1; layer <= 4; ++layer) game.world.set(first, floor+layer, Material::air);
    game.world.set(attached, floor+3, Material::air);
    game.world.set(attached, floor+4, Material::air);
    game.player.pitch += .18;
    for (int frame = 0; frame < 24; ++frame) renderer.draw(game, std::nullopt, controls.view);
    renderer.screenshot(config.smoke/"high-view.png");

    game.player.feet = {floor+24, 0};
    game.player.pitch = -pitch_limit;
    for (int frame = 0; frame < 24; ++frame) renderer.draw(game, std::nullopt, controls.view);
    const auto terrain = project_for_camera({1, 0, 0}, -eye_height-23, game.player.optical_altitude());
    const double terrain_depth = std::atanh(-terrain.y*edge_length)/edge_length;
    if (std::abs(renderer.depth_at(0, 0)*depth_distance-terrain_depth) > .07) {
        throw std::runtime_error("The terrain disappeared above the local mesh band");
    }
    game.player.pitch += .18;
    renderer.draw(game, std::nullopt, controls.view);
    renderer.screenshot(config.smoke/"high-view-remote.png");
}

void play(const Options& config, SDL_Window* window, Renderer& renderer) {
    const WorldLock lock(config.save);
    auto game = load_game(config.save, config.seed);
    Controls controls;
    controls.view.show_help = true;
    capture(game, controls);
    constexpr double fixed = 1.0/120;
    double accumulator{};
    auto last = Clock::now();
    auto autosave = last;
    auto frame_sample = last;
    unsigned frames{};
    std::optional<Hit> target;
    while (controls.running) {
        events(game, window, renderer, controls);
        const auto now = Clock::now();
        const double elapsed = std::clamp(Seconds(now-last).count(), 0.0, .05);
        last = now;
        if (++frames && now - frame_sample > std::chrono::seconds(1)) {
            controls.view.fps = frames/Seconds(now-frame_sample).count();
            frames = 0;
            frame_sample = now;
        }
        if (!controls.view.paused && !game.inventory_open) {
            const auto* keys = SDL_GetKeyboardState(nullptr);
            const Move move{static_cast<double>(keys[SDL_SCANCODE_D]-keys[SDL_SCANCODE_A]),
                static_cast<double>(keys[SDL_SCANCODE_W]-keys[SDL_SCANCODE_S]),
                keys[SDL_SCANCODE_SPACE] != 0, keys[SDL_SCANCODE_LSHIFT] != 0};
            accumulator += elapsed;
            while (accumulator >= fixed) {
                game.tick(move, fixed);
                accumulator -= fixed;
            }
            target = game.target();
        } else {
            accumulator = 0;
            target.reset();
        }
        mine(game, controls, target, elapsed);
        renderer.draw(game, target, controls.view);
        SDL_GL_SwapWindow(window);
        renderer.observe_frame(Seconds(Clock::now()-now).count());
        if (now-autosave > std::chrono::seconds(20)) {
            save_game(config.save, game);
            autosave = now;
        }
        if (elapsed < .004) SDL_Delay(1);
    }
    save_game(config.save, game);
}

}  // namespace
}  // namespace hc

int main(int argc, char** argv) {
    try {
        const auto config = hc::options(argc, argv);
        if (!config.smoke.empty()) {
            const auto* isolated = std::getenv("HYPERBOLICRAFT_HEADLESS_SMOKE");
            if (!isolated || std::string_view(isolated) != "1") {
                throw std::runtime_error("Run graphical checks with scripts/smoke-headless.sh");
            }
        }
        hc::Desktop desktop;
        if (!desktop.init(!config.smoke.empty())) throw std::runtime_error(SDL_GetError());
        hc::Renderer renderer(desktop.window.get(), hc::assets());
        if (!config.smoke.empty()) hc::smoke(config, desktop.window.get(), renderer);
        else hc::play(config, desktop.window.get(), renderer);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Hyperbolicraft: " << error.what() << '\n';
        return 1;
    }
}
