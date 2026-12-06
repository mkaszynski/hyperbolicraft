#include "mobile_touch_overlay.hpp"

#include <array>
#include <cmath>
#include <string_view>

namespace hc {
namespace {

constexpr std::size_t control_index(MobileControl control)
{
    return static_cast<std::size_t>(control);
}

void add_vertex(std::vector<TouchVertex>& mesh, float x, float y, std::array<float, 3> color, float alpha)
{
    mesh.push_back({x, y, {color[0], color[1], color[2], alpha}});
}

void add_rect(std::vector<TouchVertex>& mesh, float x, float y, float width, float height, std::array<float, 3> color, float alpha)
{
    add_vertex(mesh, x, y, color, alpha);
    add_vertex(mesh, x + width, y + height, color, alpha);
    add_vertex(mesh, x + width, y, color, alpha);
    add_vertex(mesh, x, y, color, alpha);
    add_vertex(mesh, x, y + height, color, alpha);
    add_vertex(mesh, x + width, y + height, color, alpha);
}

void add_beveled_rect(std::vector<TouchVertex>& mesh, TouchRect rect, bool active, float scale)
{
    const float bevel = 4.0F * scale;
    const float alpha = active ? 0.82F : 0.62F;
    add_rect(mesh, rect.x, rect.y, rect.width, rect.height, active ? std::array<float, 3>{0.48F, 0.49F, 0.50F} : std::array<float, 3>{0.34F, 0.35F, 0.36F}, alpha);
    add_rect(mesh, rect.x, rect.y, rect.width, bevel, {0.76F, 0.77F, 0.78F}, alpha);
    add_rect(mesh, rect.x, rect.y, bevel, rect.height, {0.68F, 0.69F, 0.70F}, alpha);
    add_rect(mesh, rect.x, rect.y + rect.height - bevel, rect.width, bevel, {0.10F, 0.11F, 0.12F}, alpha);
    add_rect(mesh, rect.x + rect.width - bevel, rect.y, bevel, rect.height, {0.08F, 0.09F, 0.10F}, alpha);
}

void add_disc(std::vector<TouchVertex>& mesh, TouchPoint2 center, float radius, std::array<float, 3> color, float alpha)
{
    constexpr int sides = 12;
    constexpr float pi = 3.1415926535F;
    for (int side = 0; side < sides; ++side) {
        const float angle_a = static_cast<float>(side) * 2.0F * pi / static_cast<float>(sides);
        const float angle_b = static_cast<float>(side + 1) * 2.0F * pi / static_cast<float>(sides);
        add_vertex(mesh, center.x, center.y, color, alpha);
        add_vertex(mesh, center.x + std::cos(angle_b) * radius, center.y + std::sin(angle_b) * radius, color, alpha);
        add_vertex(mesh, center.x + std::cos(angle_a) * radius, center.y + std::sin(angle_a) * radius, color, alpha);
    }
}

std::array<const char*, 5> glyph(char character)
{
    switch (character) {
    case 'I': return {"111", "010", "010", "010", "111"};
    case 'N': return {"101", "111", "111", "111", "101"};
    case 'Q': return {"111", "101", "101", "111", "001"};
    case 'R': return {"110", "101", "110", "101", "101"};
    case 'U': return {"101", "101", "101", "101", "111"};
    case 'V': return {"101", "101", "101", "101", "010"};
    default: return {"000", "000", "000", "000", "000"};
    }
}

void add_label(std::vector<TouchVertex>& mesh, TouchRect rect, std::string_view text, float scale)
{
    const float pixel = 3.0F * scale;
    const float glyph_width = pixel * 3.0F;
    const float gap = pixel;
    const float total_width = static_cast<float>(text.size()) * glyph_width + static_cast<float>(text.size() - 1U) * gap;
    float x = rect.x + (rect.width - total_width) * 0.5F;
    const float y = rect.y + (rect.height - pixel * 5.0F) * 0.5F;
    for (char character : text) {
        const auto rows = glyph(character);
        for (int row = 0; row < 5; ++row) {
            for (int column = 0; column < 3; ++column) {
                if (rows[static_cast<std::size_t>(row)][column] == '1') {
                    add_rect(mesh, x + static_cast<float>(column) * pixel, y + static_cast<float>(row) * pixel, pixel, pixel, {0.96F, 0.96F, 0.94F}, 0.95F);
                }
            }
        }
        x += glyph_width + gap;
    }
}

void add_arrow(std::vector<TouchVertex>& mesh, TouchRect rect, bool upward, float scale)
{
    const float center_x = rect.x + rect.width * 0.5F;
    const float shaft_width = 6.0F * scale;
    const float shaft_height = rect.height * 0.40F;
    const float tip_y = upward ? rect.y + rect.height * 0.22F : rect.y + rect.height * 0.78F;
    const float shaft_y = upward ? tip_y + rect.height * 0.18F : tip_y - rect.height * 0.18F - shaft_height;
    add_rect(mesh, center_x - shaft_width * 0.5F, shaft_y, shaft_width, shaft_height, {0.96F, 0.96F, 0.94F}, 0.95F);
    const float direction = upward ? 1.0F : -1.0F;
    add_vertex(mesh, center_x, tip_y, {0.96F, 0.96F, 0.94F}, 0.95F);
    add_vertex(mesh, center_x + rect.width * 0.24F, tip_y + direction * rect.height * 0.22F, {0.96F, 0.96F, 0.94F}, 0.95F);
    add_vertex(mesh, center_x - rect.width * 0.24F, tip_y + direction * rect.height * 0.22F, {0.96F, 0.96F, 0.94F}, 0.95F);
}

void add_mine_icon(std::vector<TouchVertex>& mesh, TouchRect rect, float scale)
{
    const float t = 5.0F * scale;
    add_rect(mesh, rect.x + rect.width * 0.46F, rect.y + rect.height * 0.27F, t, rect.height * 0.52F, {0.96F, 0.96F, 0.94F}, 0.95F);
    add_rect(mesh, rect.x + rect.width * 0.22F, rect.y + rect.height * 0.22F, rect.width * 0.56F, t, {0.96F, 0.96F, 0.94F}, 0.95F);
}

void add_place_icon(std::vector<TouchVertex>& mesh, TouchRect rect, float scale)
{
    const float inset = rect.width * 0.25F;
    const float thickness = 4.0F * scale;
    const TouchRect cube {rect.x + inset, rect.y + inset, rect.width - inset * 2.0F, rect.height - inset * 2.0F};
    add_rect(mesh, cube.x, cube.y, cube.width, thickness, {0.96F, 0.96F, 0.94F}, 0.95F);
    add_rect(mesh, cube.x, cube.y + cube.height - thickness, cube.width, thickness, {0.96F, 0.96F, 0.94F}, 0.95F);
    add_rect(mesh, cube.x, cube.y, thickness, cube.height, {0.96F, 0.96F, 0.94F}, 0.95F);
    add_rect(mesh, cube.x + cube.width - thickness, cube.y, thickness, cube.height, {0.96F, 0.96F, 0.94F}, 0.95F);
}

void add_button(std::vector<TouchVertex>& mesh, const MobileTouchController& controller, MobileControl control)
{
    const MobileControlLayout& layout = controller.layout();
    const TouchRect rect = layout.buttons[control_index(control)];
    add_beveled_rect(mesh, rect, controller.active(control), layout.scale);
    switch (control) {
    case MobileControl::sprint: add_label(mesh, rect, "RUN", layout.scale * 0.72F); break;
    case MobileControl::inventory: add_label(mesh, rect, "INV", layout.scale * 0.72F); break;
    case MobileControl::menu: add_label(mesh, rect, "Q", layout.scale); break;
    case MobileControl::jump: add_arrow(mesh, rect, true, layout.scale); break;
    case MobileControl::sneak: add_arrow(mesh, rect, false, layout.scale); break;
    case MobileControl::mine: add_mine_icon(mesh, rect, layout.scale); break;
    case MobileControl::place: add_place_icon(mesh, rect, layout.scale); break;
    default: break;
    }
}

void add_joystick(std::vector<TouchVertex>& mesh, const MobileTouchController& controller, MobileControl control)
{
    const MobileControlLayout& layout = controller.layout();
    const TouchJoystickLayout joystick = control == MobileControl::look ? layout.look : layout.move;
    const TouchPoint2 offset = controller.joystick_offset(control);
    add_disc(mesh, joystick.center, joystick.radius, {0.15F, 0.16F, 0.17F}, 0.45F);
    add_disc(mesh, joystick.center, joystick.radius * 0.90F, {0.38F, 0.39F, 0.40F}, 0.42F);
    const float thumb_radius = joystick.radius * 0.38F;
    TouchRect thumb {
        joystick.center.x + offset.x - thumb_radius,
        joystick.center.y + offset.y - thumb_radius,
        thumb_radius * 2.0F,
        thumb_radius * 2.0F,
    };
    add_beveled_rect(mesh, thumb, controller.active(control), layout.scale);
}

} // namespace

std::vector<TouchVertex> touch_overlay(const MobileTouchController& controller, bool in_world)
{
    std::vector<TouchVertex> mesh;
    mesh.reserve(720);
    if (in_world) {
        add_joystick(mesh, controller, MobileControl::look);
        add_joystick(mesh, controller, MobileControl::move);
        for (const auto control : {MobileControl::sprint, MobileControl::jump, MobileControl::sneak,
                 MobileControl::mine, MobileControl::place}) {
            add_button(mesh, controller, control);
        }
    }
    add_button(mesh, controller, MobileControl::inventory);
    add_button(mesh, controller, MobileControl::menu);
    return mesh;
}

} // namespace hc
