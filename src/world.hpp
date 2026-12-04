#pragma once

#include "topology.hpp"

#include <array>
#include <cstdint>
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
inline constexpr int chunk_tree_levels = 3;

std::int64_t slab_of(std::int64_t layer);

class World {
public:
    explicit World(std::uint64_t seed);
    Material get(const Frame& column, std::int64_t layer);
    void set(const Frame& column, std::int64_t layer, Material material);
    Tile chunk_owner(const Frame& column);
    double density(const Frame& column, std::int64_t layer);
    std::int64_t surface(const Frame& column);
    std::uint64_t seed() const { return seed_; }
    std::uint64_t revision() const { return revision_; }
    std::size_t resident_chunks() const { return chunks_.size(); }
    const Edits& edits() const { return edits_; }
    void restore(Edits edits);

private:
    struct Column {
        double elevation{};
        double moisture{};
        double temperature{};
        std::uint64_t noise_key{};
        std::array<std::uint64_t, 4> neighbor_keys{};
        std::int64_t surface{};
        bool found_surface{};
    };
    struct Ownership {
        Tile landmark;
        std::uint64_t depth{};
    };
    using Slab = std::array<Material, slab_height>;
    struct Chunk {
        std::unordered_map<Tile, Slab, TileHash> columns;
        std::uint64_t touched{};
    };

    Column& profile(const Frame& column);
    double density(const Column& column, std::int64_t layer) const;
    Material base(const Frame& column, std::int64_t layer);
    Material generated(const Frame& column, std::int64_t layer);
    Material decorate(const Frame& column, std::int64_t layer);
    bool has_tree(const Frame& column, std::int64_t top);
    int tree_height(const Frame& column) const;
    const Ownership& locate(const Frame& column);

    std::uint64_t seed_;
    std::uint64_t clock_{};
    std::uint64_t revision_{};
    Edits edits_;
    std::unordered_map<Tile, Ownership, TileHash> owners_;
    std::unordered_map<Tile, Column, TileHash> profiles_;
    std::unordered_map<Block, Chunk, BlockHash> chunks_;
};

}  // namespace hc
