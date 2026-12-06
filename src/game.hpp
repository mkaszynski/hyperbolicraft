#pragma once

#include "inventory.hpp"

#include <optional>

namespace hc {

inline constexpr double eye_height = 1.62;
inline constexpr double sneak_eye_drop = 0.45;
inline constexpr double pitch_limit = 1.54;
inline constexpr double body_height = 1.75;
inline constexpr double reach = 5.7;
inline constexpr double gravity = 36.0;
inline constexpr double jump_height = 1.5;

struct Height {
    std::int64_t layer{};
    double fraction{};
    Height shifted(double blocks) const;
    double relative_to(std::int64_t origin) const;
};

struct Player {
    Frame tile;
    Matrix view{identity};
    Height feet;
    double pitch{};
    double vertical_speed{};
    bool grounded{};
    bool sneaking{};

    double camera_height() const { return eye_height - (sneaking ? sneak_eye_drop : 0); }
};

struct Move {
    double right{};
    double forward{};
    bool jump{};
    bool sprint{};
    bool sneak{};
};

struct Hit {
    Frame tile;
    Frame adjacent;
    std::int64_t layer{};
    std::int64_t adjacent_layer{};
    int face{};
    Material material{};
    double distance{};
};

class Game {
public:
    explicit Game(std::uint64_t seed);
    void look(double yaw, double pitch);
    void tick(Move move, double seconds);
    std::optional<Hit> target(double max_reach = reach);
    bool intersects(const Player& candidate);
    bool mine(const Hit& hit);
    bool use(const Hit& hit);
    double mining_seconds(Material material) const;

    World world;
    Player player;
    Inventory inventory;
    bool inventory_open{};

private:
    std::optional<std::array<double, 2>> collision(const Player& candidate);
    bool supported(const Player& candidate);
    void move_horizontally(double right, double forward, bool stay_supported);
};

}  // namespace hc
