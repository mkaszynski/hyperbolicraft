#include "inventory.hpp"

#include <algorithm>
#include <array>
#include <vector>

namespace hc {
namespace {

inline constexpr int any_planks = -1;
constexpr int id(Material material) { return static_cast<int>(material); }

struct Recipe {
    int width{};
    int height{};
    std::array<int, 9> cells{};
    Stack output{};
};

std::vector<Recipe> recipes() {
    std::vector<Recipe> result{
        {1, 1, {id(Material::wood)}, {Material::planks, 4}},
        {1, 1, {id(Material::pine_wood)}, {Material::pine_planks, 4}},
        {1, 1, {id(Material::jungle_wood)}, {Material::jungle_planks, 4}},
        {1, 2, {any_planks, any_planks}, {Material::sticks, 4}},
        {1, 2, {id(Material::coal_ore), id(Material::sticks)}, {Material::torch, 4}},
        {2, 2, {any_planks, any_planks, any_planks, any_planks}, {Material::crafting_table, 1}},
        {3, 3, {id(Material::stone), id(Material::stone), id(Material::stone), id(Material::stone),
            0, id(Material::stone), id(Material::stone), id(Material::stone), id(Material::stone)},
            {Material::furnace, 1}},
    };
    constexpr std::array tools{
        std::pair{any_planks, Material::wood_tool},
        std::pair{id(Material::stone), Material::stone_tool},
        std::pair{id(Material::tin_bar), Material::tin_tool},
        std::pair{id(Material::copper_bar), Material::copper_tool},
        std::pair{id(Material::iron_bar), Material::iron_tool},
    };
    for (const auto& [material, tool] : tools) {
        result.push_back({3, 3, {material, material, material, 0, id(Material::sticks), 0,
            0, id(Material::sticks), 0}, {tool, 1}});
    }
    return result;
}

bool ingredient(int expected, Material actual) {
    if (expected == any_planks) {
        return actual == Material::planks || actual == Material::pine_planks || actual == Material::jungle_planks;
    }
    return expected == id(actual);
}

bool same(Stack lhs, Stack rhs) {
    return lhs.item == rhs.item && lhs.wear == rhs.wear;
}

void spend(Stack& stack, int count) {
    stack.count -= count;
    if (!stack.count) stack = {};
}

}  // namespace

bool valid_stack(Stack stack) {
    if (stack.item == Material::air) return stack.count == 0 && stack.wear == 0;
    if (stack.item >= Material::count || stack.count < 1 || stack.count > stack_limit(stack.item)) return false;
    return stack.wear >= 0 && stack.wear < std::max(1, durability(stack.item));
}

bool Inventory::add(Stack stack) {
    if (!stack.count) return true;
    auto next = slots;
    for (auto& slot : next) {
        if (!same(slot, stack)) continue;
        const int moved = std::min(stack_limit(stack.item) - slot.count, stack.count);
        slot.count += moved;
        stack.count -= moved;
    }
    for (auto& slot : next) {
        if (slot.count || !stack.count) continue;
        const int moved = std::min(stack_limit(stack.item), stack.count);
        slot = {stack.item, moved, stack.wear};
        stack.count -= moved;
    }
    if (stack.count) return false;
    slots = next;
    return true;
}

bool Inventory::click(Stack& slot, bool split) {
    if (!cursor.count) {
        if (!slot.count) return false;
        const int taken = split ? (slot.count + 1)/2 : slot.count;
        cursor = {slot.item, taken, slot.wear};
        spend(slot, taken);
        return true;
    }
    if (!slot.count || same(slot, cursor)) {
        const int moved = std::min(stack_limit(cursor.item) - slot.count, split ? 1 : cursor.count);
        if (!moved) return false;
        slot = {cursor.item, slot.count + moved, cursor.wear};
        spend(cursor, moved);
        return true;
    }
    if (split) return false;
    std::swap(cursor, slot);
    return true;
}

Stack Inventory::result() const {
    if (station == Station::furnace) {
        if (grid[1].item != Material::coal_ore) return {};
        switch (grid[0].item) {
        case Material::tin_ore: return {Material::tin_bar, 1};
        case Material::copper_ore: return {Material::copper_bar, 1};
        case Material::iron_ore: return {Material::iron_bar, 1};
        default: return {};
        }
    }

    static const auto library = recipes();
    const int size = station == Station::table ? 3 : 2;
    for (const auto& recipe : library) {
        for (int top = 0; top <= size-recipe.height; ++top) {
            for (int left = 0; left <= size-recipe.width; ++left) {
                bool match = true;
                for (int y = 0; y < size && match; ++y) {
                    for (int x = 0; x < size; ++x) {
                        const bool inside = x >= left && x < left+recipe.width && y >= top && y < top+recipe.height;
                        const int expected = inside ? recipe.cells[(y-top)*recipe.width+x-left] : 0;
                        if (!ingredient(expected, grid[y*3+x].item)) {
                            match = false;
                            break;
                        }
                    }
                }
                if (match) return recipe.output;
            }
        }
    }
    return {};
}

bool Inventory::craft() {
    const auto output = result();
    if (!output.count || (cursor.count && !same(cursor, output))
        || cursor.count + output.count > stack_limit(output.item)) return false;
    cursor = {output.item, cursor.count + output.count, output.wear};
    for (auto& slot : grid) {
        if (slot.count) spend(slot, 1);
    }
    return true;
}

bool Inventory::close() {
    auto candidate = *this;
    for (auto& stack : candidate.grid) {
        if (!candidate.add(stack)) return false;
        stack = {};
    }
    if (!candidate.add(candidate.cursor)) return false;
    candidate.cursor = {};
    candidate.station = Station::hand;
    *this = candidate;
    return true;
}

}  // namespace hc
