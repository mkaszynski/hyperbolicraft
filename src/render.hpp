#pragma once

#include "game.hpp"
#include "mobile_touch.hpp"

#include <SDL.h>
#include <filesystem>
#include <memory>

namespace hc {

struct InputView {
    int mouse_x{};
    int mouse_y{};
    double mining{};
    double fps{};
    bool paused{};
    bool show_help{};
    bool diagnostics{};
    bool browser{};
    const MobileTouchController* touch{};
};

enum class SlotKind { none, storage, crafting, output };
struct SlotHit {
    SlotKind kind{SlotKind::none};
    int index{};
};

struct RenderStats {
    double distance{};
    std::size_t columns{};
    int face_steps{};
};

class Renderer {
public:
    Renderer(SDL_Window* window, const std::filesystem::path& assets);
    ~Renderer();
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    void draw(Game& game, const std::optional<Hit>& target, const InputView& input);
    void observe_frame(double seconds);
    RenderStats stats() const;
    SlotHit slot_at(const Inventory& inventory, int x, int y) const;
    int hotbar_at(int x, int y) const;
    void screenshot(const std::filesystem::path& path) const;
    bool center_has_sky() const;
    float center_depth() const;

private:
    struct Data;
    std::unique_ptr<Data> data_;
};

}  // namespace hc
