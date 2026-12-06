#pragma once

#include "world.hpp"

namespace hc {

struct Stack {
    Material item{Material::air};
    int count{};
    int wear{};
    bool operator==(const Stack&) const = default;
};

enum class Station { hand, table, furnace };

struct Inventory {
    std::array<Stack, 36> slots{};
    std::array<Stack, 9> grid{};
    Stack cursor{};
    int selected{};
    Station station{Station::hand};

    bool add(Stack stack);
    bool click(Stack& slot, bool split);
    Stack result() const;
    bool craft();
    bool close();
    Stack& held() { return slots[static_cast<std::size_t>(selected)]; }
    const Stack& held() const { return slots[static_cast<std::size_t>(selected)]; }
};

bool valid_stack(Stack stack);

}  // namespace hc
