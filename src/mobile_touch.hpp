#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <optional>
#include <unordered_map>

namespace hc {

struct TouchPoint2 {
    float x = 0.0F;
    float y = 0.0F;
};

struct TouchRect {
    float x = 0.0F;
    float y = 0.0F;
    float width = 0.0F;
    float height = 0.0F;

    bool contains(TouchPoint2 point) const;
};

enum class MobileControl : std::uint8_t {
    none,
    look,
    move,
    sprint,
    jump,
    sneak,
    mine,
    place,
    inventory,
    menu,
    count,
};

struct TouchJoystickLayout {
    TouchPoint2 center;
    float radius = 0.0F;
};

struct MobileControlLayout {
    int width = 1;
    int height = 1;
    float scale = 1.0F;
    TouchJoystickLayout look;
    TouchJoystickLayout move;
    std::array<TouchRect, static_cast<std::size_t>(MobileControl::count)> buttons {};

    static MobileControlLayout for_viewport(int width, int height);
    MobileControl hit_test(TouchPoint2 point) const;
};

struct MobileGameplayInput {
    float forward_axis = 0.0F;
    float right_axis = 0.0F;
    bool jump = false;
    bool sneak = false;
    bool sprint = false;
    bool mining = false;
};

struct MobileOneShotActions {
    bool place = false;
    bool inventory = false;
    bool menu = false;
};

struct InventoryTouchClick {
    int x = 0;
    int y = 0;
    int button = 1;
};

class MobileTouchController {
public:
    void set_viewport(int width, int height);
    const MobileControlLayout& layout() const;

    void begin_play_touch(std::int64_t identifier, TouchPoint2 point);
    void move_play_touch(std::int64_t identifier, TouchPoint2 point);
    void end_play_touch(std::int64_t identifier);
    void cancel_all_play_touches();

    MobileGameplayInput gameplay_input() const;
    TouchPoint2 consume_look_delta(float delta_seconds);
    MobileOneShotActions consume_one_shots();
    bool active(MobileControl control) const;
    TouchPoint2 joystick_offset(MobileControl control) const;

    void begin_inventory_touch(std::int64_t identifier, TouchPoint2 point, double now_seconds);
    std::optional<InventoryTouchClick> move_inventory_touch(std::int64_t identifier, TouchPoint2 point);
    std::optional<InventoryTouchClick> end_inventory_touch(
        std::int64_t identifier,
        TouchPoint2 point,
        double now_seconds);
    std::optional<InventoryTouchClick> poll_inventory_click(double now_seconds);
    void cancel_inventory_touch();

private:
    struct ActiveTouch {
        MobileControl control = MobileControl::none;
        TouchPoint2 point;
    };

    struct InventoryTouch {
        std::int64_t identifier = 0;
        TouchPoint2 start;
        bool dragging = false;
    };

    struct PendingTap {
        TouchPoint2 point;
        double release_time = 0.0;
    };

    TouchPoint2 normalized_joystick(MobileControl control) const;
    void activate_one_shot(MobileControl control);
    void queue_inventory_click(TouchPoint2 point, int button);
    std::optional<InventoryTouchClick> take_inventory_click();

    MobileControlLayout layout_ = MobileControlLayout::for_viewport(1, 1);
    std::unordered_map<std::int64_t, ActiveTouch> active_touches_;
    MobileOneShotActions one_shots_;
    std::optional<InventoryTouch> inventory_touch_;
    std::optional<PendingTap> pending_tap_;
    std::deque<InventoryTouchClick> inventory_clicks_;
};

} // namespace hc
