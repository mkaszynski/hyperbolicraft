#pragma once

#include "topology.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <unordered_map>

namespace hc {

enum class Material : std::uint8_t {
    air, grass, dirt, stone, wood, leaves, water, crafting_table, planks,
    sticks, tin_ore, copper_ore, iron_ore, coal_ore, sand, snow,
    pine_wood, jungle_wood, pine_planks, jungle_planks, torch, furnace,
    tin_bar, copper_bar, iron_bar, wood_tool, stone_tool, tin_tool, copper_tool, iron_tool,
    count
};

std::string_view material_name(Material material);
std::string_view texture_name(Material material);
bool solid(Material material);
bool placeable(Material material);
int stack_limit(Material material);
int durability(Material material);

struct Block {
    Tile tile;
    std::int64_t layer{};
    bool operator==(const Block&) const = default;
};

struct BlockHash {
    std::size_t operator()(const Block& block) const;
};

using Edits = std::unordered_map<Block, Material, BlockHash>;
inline constexpr std::int64_t slab_height = 16;
inline constexpr std::int64_t ground_layer = 11;
inline constexpr int max_tree_height = 5;
inline constexpr int chunk_tree_levels = 3;

std::int64_t slab_of(std::int64_t layer);

class World {
public:
    explicit World(std::uint64_t seed);
    Material get(const Frame& column, std::int64_t layer);
    void read_column(const Frame& column, std::int64_t first, std::span<Material> output);
    void set(const Frame& column, std::int64_t layer, Material material);
    Tile chunk_owner(const Frame& column);
    std::uint64_t seed() const { return seed_; }
    std::uint64_t revision() const { return revision_; }
    std::size_t resident_chunks() const { return chunks_.size(); }
    const Edits& edits() const { return edits_; }
    const std::optional<Tile>& last_edited_column() const { return last_edited_column_; }
    void restore(Edits edits);

private:
    struct Ownership {
        Tile landmark;
        std::uint64_t depth{};
    };
    using Slab = std::array<Material, slab_height>;
    struct Chunk {
        std::unordered_map<Tile, Slab, TileHash> columns;
        std::uint64_t touched{};
    };

    Material generated(const Frame& column, std::int64_t layer);
    const Slab& slab(const Frame& column, std::int64_t band);
    Slab generate_slab(const Frame& column, std::int64_t band) const;
    int tree_height(const Tile& column) const;
    const Ownership& locate(const Frame& column);

    std::uint64_t seed_;
    std::uint64_t clock_{};
    std::uint64_t revision_{};
    Edits edits_;
    std::optional<Tile> last_edited_column_;
    std::unordered_map<Tile, Ownership, TileHash> owners_;
    std::unordered_map<Block, Chunk, BlockHash> chunks_;
};

}  // namespace hc
