#include "mobile_touch.hpp"

#include <algorithm>
#include <cmath>

namespace hc {
namespace {

constexpr std::size_t control_index(MobileControl control)
{
    return static_cast<std::size_t>(control);
}

float squared_distance(TouchPoint2 left, TouchPoint2 right)
{
    const float dx = left.x - right.x;
    const float dy = left.y - right.y;
    return dx * dx + dy * dy;
}

TouchRect square(float x, float y, float size)
{
    return {x, y, size, size};
}

} // namespace

bool TouchRect::contains(TouchPoint2 point) const
{
    return point.x >= x && point.x <= x + width && point.y >= y && point.y <= y + height;
}

MobileControlLayout MobileControlLayout::for_viewport(int viewport_width, int viewport_height)
{
    MobileControlLayout layout;
    layout.width = std::max(viewport_width, 1);
    layout.height = std::max(viewport_height, 1);
    layout.scale = std::clamp(static_cast<float>(layout.height) / 540.0F, 0.85F, 1.2F);

    const float edge = 14.0F * layout.scale;
    const float joystick_radius = 58.0F * layout.scale;
    const float button = 54.0F * layout.scale;
    const float gap = 8.0F * layout.scale;
    const float screen_width = static_cast<float>(layout.width);
    const float screen_height = static_cast<float>(layout.height);

    const bool narrow = screen_width < 760.0F * layout.scale || layout.height > layout.width;
    const float hotbar_clearance = narrow ? 86.0F * layout.scale : 0.0F;
    const float joystick_y = screen_height - edge - joystick_radius - hotbar_clearance;
    layout.move = {{edge + joystick_radius, joystick_y}, joystick_radius};
    layout.look = {{screen_width - edge - joystick_radius, joystick_y}, joystick_radius};

    const float top = std::max(edge, 42.0F * layout.scale);
    layout.buttons[control_index(MobileControl::menu)] = square(screen_width - edge - button, top, button);
    layout.buttons[control_index(MobileControl::inventory)] =
        square(screen_width - edge - button * 2.0F - gap, top, button);
    const float controls_above_joystick = joystick_y - joystick_radius - button - gap;
    const float sprint_y = std::max(top + button + gap, controls_above_joystick);
    layout.buttons[control_index(MobileControl::sprint)] = square(edge, sprint_y, button);

    const float action_x = screen_width - edge - button * 2.0F - gap;
    const float action_y = std::max(top + button + gap, sprint_y - button - gap);
    layout.buttons[control_index(MobileControl::mine)] = square(action_x, action_y, button);
    layout.buttons[control_index(MobileControl::place)] = square(action_x + button + gap, action_y, button);
    layout.buttons[control_index(MobileControl::jump)] = square(action_x, action_y + button + gap, button);
    layout.buttons[control_index(MobileControl::sneak)] = square(action_x + button + gap, action_y + button + gap, button);
    return layout;
}

MobileControl MobileControlLayout::hit_test(TouchPoint2 point) const
{
    for (MobileControl control : {
             MobileControl::menu,
             MobileControl::inventory,
             MobileControl::sprint,
             MobileControl::mine,
             MobileControl::place,
             MobileControl::jump,
             MobileControl::sneak,
         }) {
        if (buttons[control_index(control)].contains(point)) {
            return control;
        }
    }
    if (squared_distance(point, look.center) <= look.radius * look.radius) {
        return MobileControl::look;
    }
    if (squared_distance(point, move.center) <= move.radius * move.radius) {
        return MobileControl::move;
    }
    return MobileControl::none;
}

void MobileTouchController::set_viewport(int width, int height)
{
    if (layout_.width == std::max(width, 1) && layout_.height == std::max(height, 1)) {
        return;
    }
    layout_ = MobileControlLayout::for_viewport(width, height);
    cancel_all_play_touches();
    cancel_inventory_touch();
}

const MobileControlLayout& MobileTouchController::layout() const
{
    return layout_;
}

void MobileTouchController::begin_play_touch(std::int64_t identifier, TouchPoint2 point)
{
    const MobileControl control = layout_.hit_test(point);
    if (control == MobileControl::none) {
        return;
    }
    for (const auto& [other_identifier, touch] : active_touches_) {
        (void)other_identifier;
        if (touch.control == control) {
            return;
        }
    }
    active_touches_[identifier] = {control, point};
    activate_one_shot(control);
}

void MobileTouchController::move_play_touch(std::int64_t identifier, TouchPoint2 point)
{
    const auto found = active_touches_.find(identifier);
    if (found != active_touches_.end()) {
        found->second.point = point;
    }
}

void MobileTouchController::end_play_touch(std::int64_t identifier)
{
    active_touches_.erase(identifier);
}

void MobileTouchController::cancel_all_play_touches()
{
    active_touches_.clear();
    one_shots_ = {};
}

MobileGameplayInput MobileTouchController::gameplay_input() const
{
    TouchPoint2 movement = normalized_joystick(MobileControl::move);
    constexpr float dead_zone = 0.14F;
    const float length = std::sqrt(movement.x * movement.x + movement.y * movement.y);
    if (length <= dead_zone) {
        movement = {};
    } else {
        const float scaled_length = std::min(1.0F, (length - dead_zone) / (1.0F - dead_zone));
        movement.x = movement.x / length * scaled_length;
        movement.y = movement.y / length * scaled_length;
    }
    MobileGameplayInput result;
    result.forward_axis = -movement.y;
    result.right_axis = movement.x;
    result.jump = active(MobileControl::jump);
    result.sneak = active(MobileControl::sneak);
    result.sprint = active(MobileControl::sprint);
    result.mining = active(MobileControl::mine);
    return result;
}

TouchPoint2 MobileTouchController::consume_look_delta(float delta_seconds)
{
    const TouchPoint2 look = normalized_joystick(MobileControl::look);
    constexpr float pixels_per_second = 1520.0F;
    return {
        look.x * pixels_per_second * std::max(delta_seconds, 0.0F),
        look.y * pixels_per_second * std::max(delta_seconds, 0.0F),
    };
}

MobileOneShotActions MobileTouchController::consume_one_shots()
{
    const MobileOneShotActions result = one_shots_;
    one_shots_ = {};
    return result;
}

bool MobileTouchController::active(MobileControl control) const
{
    return std::any_of(active_touches_.begin(), active_touches_.end(), [control](const auto& entry) {
        return entry.second.control == control;
    });
}

TouchPoint2 MobileTouchController::joystick_offset(MobileControl control) const
{
    const TouchPoint2 normalized = normalized_joystick(control);
    const float radius = control == MobileControl::look ? layout_.look.radius : layout_.move.radius;
    return {normalized.x * radius, normalized.y * radius};
}

void MobileTouchController::begin_inventory_touch(std::int64_t identifier, TouchPoint2 point, double)
{
    if (!inventory_touch_.has_value()) {
        inventory_touch_ = InventoryTouch {identifier, point, false};
    }
}

std::optional<InventoryTouchClick> MobileTouchController::move_inventory_touch(std::int64_t identifier, TouchPoint2 point)
{
    if (!inventory_touch_.has_value() || inventory_touch_->identifier != identifier) {
        return std::nullopt;
    }
    const float drag_threshold = std::max(8.0F, 10.0F * layout_.scale);
    if (!inventory_touch_->dragging && squared_distance(inventory_touch_->start, point) >= drag_threshold * drag_threshold) {
        inventory_touch_->dragging = true;
        if (pending_tap_.has_value()) {
            queue_inventory_click(pending_tap_->point, 1);
            pending_tap_.reset();
        }
        queue_inventory_click(inventory_touch_->start, 1);
        return take_inventory_click();
    }
    return std::nullopt;
}

std::optional<InventoryTouchClick> MobileTouchController::end_inventory_touch(
    std::int64_t identifier,
    TouchPoint2 point,
    double now_seconds)
{
    if (!inventory_touch_.has_value() || inventory_touch_->identifier != identifier) {
        return std::nullopt;
    }
    const bool dragging = inventory_touch_->dragging;
    inventory_touch_.reset();
    if (dragging) {
        queue_inventory_click(point, 1);
        return take_inventory_click();
    }

    constexpr double double_tap_seconds = 0.26;
    const float double_tap_distance = std::max(12.0F, 14.0F * layout_.scale);
    if (
        pending_tap_.has_value() &&
        now_seconds - pending_tap_->release_time <= double_tap_seconds &&
        squared_distance(point, pending_tap_->point) <= double_tap_distance * double_tap_distance) {
        pending_tap_.reset();
        queue_inventory_click(point, 2);
        return take_inventory_click();
    }
    if (pending_tap_.has_value()) {
        queue_inventory_click(pending_tap_->point, 1);
    }
    pending_tap_ = PendingTap {point, now_seconds};
    return take_inventory_click();
}

std::optional<InventoryTouchClick> MobileTouchController::poll_inventory_click(double now_seconds)
{
    constexpr double double_tap_seconds = 0.26;
    if (!pending_tap_.has_value() || now_seconds - pending_tap_->release_time < double_tap_seconds) {
        return take_inventory_click();
    }
    const TouchPoint2 point = pending_tap_->point;
    pending_tap_.reset();
    queue_inventory_click(point, 1);
    return take_inventory_click();
}

void MobileTouchController::cancel_inventory_touch()
{
    inventory_touch_.reset();
    pending_tap_.reset();
    inventory_clicks_.clear();
}

TouchPoint2 MobileTouchController::normalized_joystick(MobileControl control) const
{
    const TouchJoystickLayout* joystick = nullptr;
    if (control == MobileControl::look) {
        joystick = &layout_.look;
    } else if (control == MobileControl::move) {
        joystick = &layout_.move;
    } else {
        return {};
    }
    const auto found = std::find_if(active_touches_.begin(), active_touches_.end(), [control](const auto& entry) {
        return entry.second.control == control;
    });
    if (found == active_touches_.end()) {
        return {};
    }
    TouchPoint2 result {
        (found->second.point.x - joystick->center.x) / joystick->radius,
        (found->second.point.y - joystick->center.y) / joystick->radius,
    };
    const float length = std::sqrt(result.x * result.x + result.y * result.y);
    if (length > 1.0F) {
        result.x /= length;
        result.y /= length;
    }
    return result;
}

void MobileTouchController::activate_one_shot(MobileControl control)
{
    switch (control) {
    case MobileControl::place:
        one_shots_.place = true;
        break;
    case MobileControl::inventory:
        one_shots_.inventory = true;
        break;
    case MobileControl::menu:
        one_shots_.menu = true;
        break;
    default:
        break;
    }
}

void MobileTouchController::queue_inventory_click(TouchPoint2 point, int button)
{
    inventory_clicks_.push_back({
        static_cast<int>(std::lround(point.x)),
        static_cast<int>(std::lround(point.y)),
        button,
    });
}

std::optional<InventoryTouchClick> MobileTouchController::take_inventory_click()
{
    if (inventory_clicks_.empty()) {
        return std::nullopt;
    }
    const InventoryTouchClick click = inventory_clicks_.front();
    inventory_clicks_.pop_front();
    return click;
}

} // namespace hc
