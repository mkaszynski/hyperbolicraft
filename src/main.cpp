#include "render.hpp"
#include "render_distance.hpp"

#include <SDL_ttf.h>
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#else
#include "save.hpp"
#include <fontconfig/fontconfig.h>
#endif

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

constexpr std::uint64_t default_seed = 539589;

#ifdef __EMSCRIPTEN__
EM_JS(void, report_capture, (bool wanted), { Module.onCapture?.(Boolean(wanted)); });
EM_JS(void, report_error, (const char* message), { Module.onGameError?.(UTF8ToString(message)); });
EM_JS(void, report_frame, (int columns, bool paused, bool inventory, bool touch, int selected, bool sneaking,
    double height, double pitch, double x, double z, unsigned tile, int edits, int cursor, int held, int station, int output), {
    Module.onGameFrame?.({ columns, paused: !!paused, inventory: !!inventory, touch: !!touch, selected,
        sneaking: !!sneaking, height, pitch, x, z, tile: tile >>> 0, edits, cursor, held, station, output });
});
#endif

#ifndef __EMSCRIPTEN__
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
    std::uint64_t seed{default_seed};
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
#endif

std::filesystem::path assets() {
#ifdef __EMSCRIPTEN__
    return "/assets";
#else
    const std::unique_ptr<char, decltype(&SDL_free)> base(SDL_GetBasePath(), SDL_free);
    if (!base) throw std::runtime_error(SDL_GetError());
    const auto directory = std::filesystem::path(base.get());
    for (const auto& path : {directory/"assets", directory/"../share/hyperbolicraft"}) {
        if (std::filesystem::exists(path/"grass.png")) return path;
    }
    throw std::runtime_error("Hyperbolicraft textures could not be found beside the executable");
#endif
}

struct Desktop {
    std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> window{nullptr, SDL_DestroyWindow};
    SDL_GLContext context{};

    bool init(bool test) {
        SDL_SetMainReady();
        SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
        SDL_SetHint(SDL_HINT_MOUSE_TOUCH_EVENTS, "0");
#ifdef __EMSCRIPTEN__
        SDL_SetHint(SDL_HINT_EMSCRIPTEN_KEYBOARD_ELEMENT, "#canvas");
#endif
        if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) || TTF_Init()) return false;
#ifdef __EMSCRIPTEN__
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
#else
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);
#endif
        SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
        SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
        window.reset(SDL_CreateWindow("Hyperbolicraft", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
            test ? 960 : 1280, test ? 600 : 760, SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI));
        if (!window) return false;
#ifndef __EMSCRIPTEN__
        SDL_SetWindowMinimumSize(window.get(), 800, 540);
#endif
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
#ifndef __EMSCRIPTEN__
        FcFini();
#endif
    }
};

struct Controls {
    InputView view;
    MobileTouchController mobile;
    bool running{true};
    bool left{};
    bool jump_requested{};
    std::optional<Block> mining_block;
    Material mining_item{Material::air};
    double progress{};
};

void capture(const Game& game, const Controls& controls) {
    const bool relative = !game.inventory_open && !controls.view.paused && !controls.view.touch;
#ifdef __EMSCRIPTEN__
    report_capture(relative);
#endif
    SDL_SetRelativeMouseMode(relative ? SDL_TRUE : SDL_FALSE);
}

void cancel_input(Controls& controls) {
    controls.left = false;
    controls.jump_requested = false;
    controls.mobile.cancel_all_play_touches();
    controls.mobile.cancel_inventory_touch();
}

void pause(Game& game, Controls& controls, bool paused) {
    controls.view.paused = paused;
    cancel_input(controls);
    capture(game, controls);
}

void input_mode(Game& game, Controls& controls, bool touch) {
    if (static_cast<bool>(controls.view.touch) == touch) return;
    cancel_input(controls);
    controls.view.touch = touch ? &controls.mobile : nullptr;
    capture(game, controls);
}

void toggle_inventory(Game& game, Controls& controls) {
    if (game.inventory_open && !game.inventory.close()) return;
    game.inventory_open = !game.inventory_open;
    cancel_input(controls);
    capture(game, controls);
}

void use_target(Game& game, Controls& controls) {
    if (const auto target = game.target(); target && game.use(*target) && game.inventory_open) {
        cancel_input(controls);
        capture(game, controls);
    }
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

void inventory_touch(Game& game, SDL_Window* window, const Renderer& renderer, Controls& controls,
    const std::optional<InventoryTouchClick>& click) {
    if (!click) return;
    pointer(window, controls, click->x, click->y);
    click_inventory(game, renderer, controls, click->button == 2);
}

void finger_event(Game& game, const Renderer& renderer, Controls& controls,
    SDL_Window* window, const SDL_TouchFingerEvent& finger) {
    if (finger.type == SDL_FINGERDOWN) input_mode(game, controls, true);
    if (!controls.view.touch) return;
    int width{}, height{};
    SDL_GetWindowSize(window, &width, &height);
    controls.mobile.set_viewport(width, height);
    const TouchPoint2 point{finger.x*width, finger.y*height};
    const auto control = controls.mobile.layout().hit_test(point);
    const auto ticks = SDL_GetTicks64();
    const auto age = static_cast<Uint32>(ticks) - finger.timestamp;
    const double now = static_cast<double>(ticks - std::min<Uint64>(ticks, age))/1000.0;
    if (finger.type == SDL_FINGERDOWN) {
        if (control == MobileControl::menu || (control == MobileControl::inventory && !controls.view.paused)) {
            controls.mobile.begin_play_touch(finger.fingerId, point);
        } else if (!controls.view.paused && game.inventory_open) {
            controls.mobile.begin_inventory_touch(finger.fingerId, point, now);
        } else if (!controls.view.paused) {
            if (control == MobileControl::none) {
                pointer(window, controls, static_cast<int>(point.x), static_cast<int>(point.y));
                const int slot = renderer.hotbar_at(controls.view.mouse_x, controls.view.mouse_y);
                if (slot >= 0) game.inventory.selected = slot;
            } else {
                controls.mobile.begin_play_touch(finger.fingerId, point);
                if (control == MobileControl::jump) controls.jump_requested = true;
            }
        }
    } else if (finger.type == SDL_FINGERMOTION) {
        controls.mobile.move_play_touch(finger.fingerId, point);
        if (game.inventory_open) {
            inventory_touch(game, window, renderer, controls, controls.mobile.move_inventory_touch(finger.fingerId, point));
            pointer(window, controls, static_cast<int>(point.x), static_cast<int>(point.y));
        }
    } else {
        controls.mobile.end_play_touch(finger.fingerId);
        if (game.inventory_open) {
            inventory_touch(game, window, renderer, controls,
                controls.mobile.end_inventory_touch(finger.fingerId, point, now));
        }
    }
}

void events(Game& game, SDL_Window* window, const Renderer& renderer, Controls& controls) {
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
        switch (event.type) {
        case SDL_QUIT: controls.running = false; break;
        case SDL_WINDOWEVENT:
            if (event.window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
                if (game.inventory_open) cancel_input(controls);
                else pause(game, controls, true);
            }
            break;
        case SDL_KEYDOWN:
            if (event.key.repeat) break;
            input_mode(game, controls, false);
            switch (const auto key = event.key.keysym.sym) {
            case SDLK_ESCAPE:
                if (game.inventory_open) toggle_inventory(game, controls);
                else pause(game, controls, !controls.view.paused);
                break;
            case SDLK_q:
                if (controls.view.paused && !controls.view.browser) controls.running = false;
                break;
            case SDLK_t:
            case SDLK_e:
                if (!controls.view.paused) toggle_inventory(game, controls);
                break;
            case SDLK_F1: controls.view.show_help = !controls.view.show_help; break;
            case SDLK_F3: controls.view.diagnostics = !controls.view.diagnostics; break;
            case SDLK_SPACE:
                controls.jump_requested = !controls.view.paused && !game.inventory_open;
                break;
            default:
                if (key >= SDLK_1 && key <= SDLK_9) game.inventory.selected = key-SDLK_1;
                break;
            }
            break;
        case SDL_MOUSEMOTION:
            if (controls.view.touch) break;
            if (game.inventory_open) pointer(window, controls, event.motion.x, event.motion.y);
            else if (!controls.view.paused) game.look(event.motion.xrel*0.0025, -event.motion.yrel*0.0025);
            break;
        case SDL_MOUSEWHEEL:
            input_mode(game, controls, false);
            if (!game.inventory_open && !controls.view.paused) {
                const int next = (game.inventory.selected + 9 - (event.wheel.y % 9)) % 9;
                game.inventory.selected = next;
            }
            break;
        case SDL_MOUSEBUTTONDOWN:
            if (event.button.which == SDL_TOUCH_MOUSEID) break;
            input_mode(game, controls, false);
            if (controls.view.paused) break;
            if (game.inventory_open) {
                pointer(window, controls, event.button.x, event.button.y);
                click_inventory(game, renderer, controls, event.button.button == SDL_BUTTON_RIGHT);
            } else if (event.button.button == SDL_BUTTON_LEFT) {
                controls.left = true;
                controls.progress = 0;
            } else if (event.button.button == SDL_BUTTON_RIGHT) {
                use_target(game, controls);
            }
            break;
        case SDL_MOUSEBUTTONUP:
            if (event.button.button == SDL_BUTTON_LEFT) controls.left = false;
            break;
        case SDL_FINGERDOWN:
        case SDL_FINGERMOTION:
        case SDL_FINGERUP:
            finger_event(game, renderer, controls, window, event.tfinger);
            break;
        default: break;
        }
    }
}

void mine(Game& game, Controls& controls, const std::optional<Hit>& target, double elapsed) {
    const bool holding = controls.left || (controls.view.touch && controls.mobile.active(MobileControl::mine));
    if (!holding || !target || game.inventory_open || controls.view.paused) {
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

#ifndef __EMSCRIPTEN__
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
    constexpr auto floor = 95;
    constexpr std::array palette{Material::grass, Material::sand, Material::pine_planks, Material::stone};
    for (const auto& tile : neighborhood(first, 8)) {
        const auto material = palette[TileHash{}(tile.frame.center)%palette.size()];
        game.world.set(tile.frame, floor, material);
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
    game.world.set(far_tile, floor+3, Material::wood);
    const auto check_depth = [&](const Frame& tile, std::int64_t layer, int face_crossings) {
        const auto hit = game.target();
        if (!hit || hit->tile.center != tile.center || hit->layer != layer) {
            throw std::runtime_error("The crosshair picked a different block than the depth fixture expected");
        }
        for (int frame = 0; frame < 16; ++frame) renderer.draw(game, std::nullopt, controls.view);
        const double r = (2*face_crossings-1)*std::atanh(half_width);
        const double optical_depth = CameraRay(0).face_parameter(std::tanh(r));
        const double expected = far_plane/(far_plane-near_plane)*(1-near_plane/optical_depth);
        if (std::abs(renderer.center_depth()-expected) > .0012) {
            throw std::runtime_error("Rendered depth at the crosshair disagreed with picking");
        }
    };
    check_depth(near_tile, floor+2, 2);
    game.world.set(near_tile, floor+2, Material::air);
    check_depth(far_tile, floor+3, 3);
    renderer.screenshot(config.smoke/"projection-depth.png");
    game.world.set(far_tile, floor+3, Material::air);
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
}

#endif

struct Session {
    Game game;
    SDL_Window* window;
    Renderer& renderer;
    Controls controls;
    constexpr static double fixed = 1.0/120;
    double accumulator{};
    Clock::time_point last{Clock::now()};
    Clock::time_point frame_sample{last};
    unsigned frames{};

    Session(Game initial, SDL_Window* surface, Renderer& display)
        : game(std::move(initial)), window(surface), renderer(display) {
        controls.view.show_help = true;
    }

    void frame() {
        if (controls.view.touch) {
            int width{}, height{};
            SDL_GetWindowSize(window, &width, &height);
            controls.mobile.set_viewport(width, height);
        }
        events(game, window, renderer, controls);
        if (!controls.running) return;
        const auto now = Clock::now();
        const double elapsed = std::clamp(Seconds(now-last).count(), 0.0, .05);
        last = now;
        if (++frames && now - frame_sample > std::chrono::seconds(1)) {
            controls.view.fps = frames/Seconds(now-frame_sample).count();
            frames = 0;
            frame_sample = now;
        }
        if (controls.view.touch) {
            const auto actions = controls.mobile.consume_one_shots();
            if (actions.menu) {
                if (game.inventory_open) toggle_inventory(game, controls);
                else pause(game, controls, !controls.view.paused);
            } else if (actions.inventory && !controls.view.paused) {
                toggle_inventory(game, controls);
            } else if (actions.place && !controls.view.paused && !game.inventory_open) {
                use_target(game, controls);
            }
            if (game.inventory_open) {
                const double seconds = static_cast<double>(SDL_GetTicks64())/1000.0;
                inventory_touch(game, window, renderer, controls, controls.mobile.poll_inventory_click(seconds));
            }
        }

        std::optional<Hit> target;
        if (!controls.view.paused && !game.inventory_open) {
            accumulator += elapsed;
            const auto* keys = SDL_GetKeyboardState(nullptr);
            Move move{static_cast<double>(keys[SDL_SCANCODE_D]-keys[SDL_SCANCODE_A]),
                static_cast<double>(keys[SDL_SCANCODE_W]-keys[SDL_SCANCODE_S]),
                keys[SDL_SCANCODE_SPACE] != 0,
                keys[SDL_SCANCODE_R] != 0,
                keys[SDL_SCANCODE_LSHIFT] || keys[SDL_SCANCODE_RSHIFT]};
            if (controls.view.touch) {
                const auto input = controls.mobile.gameplay_input();
                move = {input.right_axis, input.forward_axis, input.jump, input.sprint, input.sneak};
                const auto look = controls.mobile.consume_look_delta(static_cast<float>(elapsed));
                if (look.x || look.y) game.look(look.x*.0025, -look.y*.0025);
            }
            move.jump = move.jump || controls.jump_requested;
            while (accumulator >= fixed) {
                game.tick(move, fixed);
                accumulator -= fixed;
                controls.jump_requested = false;
            }
            target = game.target();
        } else {
            accumulator = 0;
        }
        mine(game, controls, target, elapsed);
        renderer.draw(game, target, controls.view);
        SDL_GL_SwapWindow(window);
        renderer.observe_frame(Seconds(Clock::now()-now).count());
#ifndef __EMSCRIPTEN__
        if (elapsed < .004) SDL_Delay(1);
#endif
    }
};

#ifndef __EMSCRIPTEN__
void play(const Options& config, SDL_Window* window, Renderer& renderer) {
    const WorldLock lock(config.save);
    Session session(load_game(config.save, config.seed), window, renderer);
    capture(session.game, session.controls);
    auto autosave = Clock::now();
    while (session.controls.running) {
        session.frame();
        const auto now = session.last;
        if (now-autosave > std::chrono::seconds(20)) {
            save_game(config.save, session.game);
            autosave = now;
        }
    }
    save_game(config.save, session.game);
}
#endif

#ifdef __EMSCRIPTEN__
struct Browser {
    Desktop desktop;
    std::unique_ptr<Renderer> renderer;
    std::unique_ptr<Session> session;
    bool ready{};
    bool started{};
    bool observe{};
};

Browser browser;

void browser_frame() {
    try {
        auto& session = *browser.session;
        session.frame();
        const auto stats = session.renderer.stats();
        if (!browser.ready && stats.columns > 0) {
            browser.ready = true;
            EM_ASM({ Module.onGameReady?.(); });
        }
        if (browser.observe) {
            const auto& player = session.game.player;
            report_frame(static_cast<int>(stats.columns), session.controls.view.paused, session.game.inventory_open,
                static_cast<bool>(session.controls.view.touch), session.game.inventory.selected, player.sneaking,
                player.feet.relative_to(ground_layer), player.pitch, player.view[1][0], player.view[2][0],
                static_cast<std::uint32_t>(TileHash{}(player.tile.center)),
                static_cast<int>(session.game.world.revision()), session.game.inventory.cursor.count,
                session.game.inventory.held().count, static_cast<int>(session.game.inventory.station),
                session.game.inventory.result().count);
        }
    } catch (const std::exception& error) {
        emscripten_cancel_main_loop();
        report_error(error.what());
    }
}
#endif

}  // namespace
}  // namespace hc

#ifdef __EMSCRIPTEN__
extern "C" {

EMSCRIPTEN_KEEPALIVE void hc_begin(int touch) {
    auto& browser = hc::browser;
    if (!browser.ready || browser.started) return;
    browser.started = true;
    auto& session = *browser.session;
    hc::input_mode(session.game, session.controls, touch != 0);
    hc::pause(session.game, session.controls, false);
}

EMSCRIPTEN_KEEPALIVE int hc_pointer(int touch) {
    auto& browser = hc::browser;
    if (!browser.started) return 0;
    auto& session = *browser.session;
    hc::input_mode(session.game, session.controls, touch != 0);
    if (!touch && session.controls.view.paused && !session.game.inventory_open) {
        hc::pause(session.game, session.controls, false);
        return 1;
    }
    return 0;
}

EMSCRIPTEN_KEEPALIVE void hc_lost_focus() {
    if (auto& session = hc::browser.session) {
        SDL_ResetKeyboard();
        if (session->game.inventory_open) hc::cancel_input(session->controls);
        else hc::pause(session->game, session->controls, true);
    }
}

EMSCRIPTEN_KEEPALIVE void hc_cancel_touch() {
    if (auto& session = hc::browser.session) hc::cancel_input(session->controls);
}

EMSCRIPTEN_KEEPALIVE void hc_resize(int width, int height) {
    auto* window = hc::browser.desktop.window.get();
    if (window && width > 0 && height > 0) SDL_SetWindowSize(window, width, height);
}

EMSCRIPTEN_KEEPALIVE void hc_stop() {
    emscripten_cancel_main_loop();
}

}

int main() {
    try {
        auto& browser = hc::browser;
        if (!browser.desktop.init(false)) throw std::runtime_error(SDL_GetError());
        auto* window = browser.desktop.window.get();
        browser.renderer = std::make_unique<hc::Renderer>(window, hc::assets());
        browser.session = std::make_unique<hc::Session>(hc::Game(hc::default_seed), window, *browser.renderer);
        browser.session->controls.view.browser = true;
        browser.session->controls.view.paused = true;
        browser.observe = EM_ASM_INT({ return typeof Module.onGameFrame === 'function'; });
        emscripten_set_main_loop(hc::browser_frame, 0, false);
    } catch (const std::exception& error) {
        hc::report_error(error.what());
        return 1;
    }
}
#else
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
#endif
