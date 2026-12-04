#include "world.hpp"

#include <algorithm>
#include <array>
#include <utility>

namespace hc {
namespace {

struct MaterialInfo {
    std::string_view texture;
    std::string_view label;
};

constexpr std::array<MaterialInfo, static_cast<std::size_t>(Material::count)> materials{{
    {"", "Air"}, {"grass", "Grass"}, {"dirt", "Dirt"}, {"stone", "Stone"},
    {"wood", "Oak log"}, {"leaves", "Leaves"}, {"water", "Water"},
    {"crafting_table", "Crafting table"}, {"planks", "Oak planks"}, {"sticks", "Sticks"},
    {"tin_ore", "Tin ore"}, {"copper_ore", "Copper ore"}, {"iron_ore", "Iron ore"},
    {"coal_ore", "Coal"}, {"sand", "Sand"}, {"snow", "Snow"},
    {"pine_wood", "Pine log"}, {"jungle_wood", "Jungle log"}, {"pine_planks", "Pine planks"},
    {"jungle_planks", "Jungle planks"}, {"torch", "Torch"}, {"furnace", "Furnace"},
    {"tin_bar", "Tin ingot"}, {"copper_bar", "Copper ingot"}, {"iron_bar", "Iron ingot"},
    {"wood_tool", "Wood pickaxe"}, {"stone_tool", "Stone pickaxe"}, {"tin_tool", "Tin pickaxe"},
    {"copper_tool", "Copper pickaxe"}, {"iron_tool", "Iron pickaxe"}
}};

constexpr std::size_t max_chunks = 768;

std::uint64_t vertical_hash(std::uint64_t seed, std::int64_t y) {
    return mix(seed ^ mix(static_cast<std::uint64_t>(y)));
}

Material underground(std::uint64_t key, std::int64_t layer) {
    if (layer == ground_layer) return Material::grass;
    if (layer >= ground_layer-3) return Material::dirt;
    const auto ore = vertical_hash(key ^ 0x78b91ULL, layer);
    if (layer <= 7 && ore % 149 == 0) return Material::iron_ore;
    if (ore % 89 == 0) return Material::copper_ore;
    if (ore % 113 == 0) return Material::tin_ore;
    if (ore % 47 == 0) return Material::coal_ore;
    return Material::stone;
}

}  // namespace

std::string_view material_name(Material material) {
    return materials[static_cast<std::size_t>(material)].label;
}

std::string_view texture_name(Material material) {
    return materials[static_cast<std::size_t>(material)].texture;
}

bool solid(Material material) {
    return placeable(material) && material != Material::torch;
}

bool placeable(Material material) {
    return material > Material::air && material <= Material::furnace
        && material != Material::sticks && material != Material::water;
}

int durability(Material material) {
    constexpr std::array values{200, 400, 700, 850, 1200};
    if (material < Material::wood_tool || material >= Material::count) return 0;
    return values[static_cast<unsigned>(material) - static_cast<unsigned>(Material::wood_tool)];
}

int stack_limit(Material material) {
    return material == Material::air ? 0 : (durability(material) ? 1 : 64);
}

std::size_t BlockHash::operator()(const Block& block) const {
    return mix(TileHash{}(block.tile) ^ mix(static_cast<std::uint64_t>(block.layer)));
}

std::int64_t slab_of(std::int64_t layer) {
    return layer/slab_height - (layer%slab_height < 0 ? 1 : 0);
}

World::World(std::uint64_t seed) : seed_(seed) {
    const Tile root = Frame{}.center;
    owners_.emplace(root, Ownership{root, 0});
}

const World::Ownership& World::locate(const Frame& column) {
    if (owners_.size() > 50000) {
        owners_.clear();
        const Tile root = Frame{}.center;
        owners_.emplace(root, Ownership{root, 0});
    }
    Frame current = column;
    std::vector<Tile> uncached;
    auto found = owners_.find(current.center);
    while (found == owners_.end()) {
        Frame next = parent(current);
        if (next.center == current.center) {
            found = owners_.emplace(current.center, Ownership{current.center, 0}).first;
            break;
        }
        uncached.push_back(std::move(current.center));
        current = std::move(next);
        found = owners_.find(current.center);
    }
    auto owner = found->second;
    for (auto i = uncached.rbegin(); i != uncached.rend(); ++i) {
        if (++owner.depth % chunk_tree_levels == 0) owner.landmark = *i;
        owners_.emplace(*i, owner);
    }
    return owners_.at(column.center);
}

Tile World::chunk_owner(const Frame& column) {
    return locate(column).landmark;
}

int World::tree_height(const Tile& column) const {
    // Leave the spawn tile and its immediate neighbors open.
    if (column[0] == Quad{1, 0} || column[0] == Quad{0, 1}) return 0;
    const auto hash = mix(TileHash{}(column) ^ seed_ ^ 0x193cbaa7ULL);
    return hash % 12 == 0 ? 3 + static_cast<int>((hash >> 32) % 3) : 0;
}

World::Slab World::generate_slab(const Frame& column, std::int64_t band) const {
    Slab result{};
    const auto first = band * slab_height;
    const auto last = first + slab_height - 1;
    if (first > ground_layer + max_tree_height + 1) return result;

    const auto key = TileHash{}(column.center) ^ seed_;
    if (first <= ground_layer) {
        const auto bottom_count = last <= ground_layer ? slab_height : ground_layer - first + 1;
        for (std::int64_t i = 0; i < bottom_count; ++i) result[i] = underground(key, first+i);
    }
    if (last <= ground_layer) return result;

    // Crown generation reads exact neighbor addresses, so it can span a chunk edge.
    const auto put = [&](std::int64_t layer, Material material, bool overwrite) {
        if (layer < first || layer > last) return;
        auto& current = result[static_cast<std::size_t>(layer-first)];
        if (overwrite || current == Material::air) current = material;
    };
    const auto trunk = tree_height(column.center);
    const auto species = mix(key ^ 0x632c07ULL) % 7;
    const auto log = species == 0 ? Material::pine_wood : (species == 1 ? Material::jungle_wood : Material::wood);
    for (int y = 1; y <= trunk; ++y) put(ground_layer+y, log, true);
    if (trunk) put(ground_layer+trunk+1, Material::leaves, true);
    for (int side = 0; side < 4; ++side) {
        const auto neighbor = tree_height(column.across(side).center);
        if (neighbor) {
            put(ground_layer+std::max(3, neighbor-1), Material::leaves, false);
            put(ground_layer+neighbor, Material::leaves, false);
        }
    }
    return result;
}

const World::Slab& World::slab(const Frame& column, std::int64_t band) {
    const Block chunk_key{locate(column).landmark, band};
    auto chunk = chunks_.find(chunk_key);
    if (chunk == chunks_.end()) {
        if (chunks_.size() >= max_chunks) {
            const auto oldest = std::min_element(chunks_.begin(), chunks_.end(),
                [](const auto& a, const auto& b) { return a.second.touched < b.second.touched; });
            chunks_.erase(oldest);
        }
        chunk = chunks_.try_emplace(chunk_key).first;
    }
    chunk->second.touched = ++clock_;
    auto entry = chunk->second.columns.find(column.center);
    if (entry == chunk->second.columns.end()) {
        entry = chunk->second.columns.emplace(column.center, generate_slab(column, band)).first;
    }
    return entry->second;
}

Material World::generated(const Frame& column, std::int64_t layer) {
    if (layer > ground_layer + max_tree_height + 1) return Material::air;
    const auto band = slab_of(layer);
    return slab(column, band)[static_cast<std::size_t>(layer-band*slab_height)];
}

Material World::get(const Frame& column, std::int64_t layer) {
    if (!edits_.empty()) {
        if (const auto edit = edits_.find({column.center, layer}); edit != edits_.end()) return edit->second;
    }
    return generated(column, layer);
}

void World::read_column(const Frame& column, std::int64_t first, std::span<Material> output) {
    const auto count = static_cast<std::int64_t>(output.size());
    const auto last_generated = ground_layer + max_tree_height + 1;
    std::int64_t offset = 0;
    while (offset < count && first+offset <= last_generated) {
        const auto layer = first+offset;
        const auto band = slab_of(layer);
        const auto local = layer-band*slab_height;
        const auto length = std::min(slab_height-local, count-offset);
        const auto& materials = slab(column, band);
        std::copy_n(materials.begin()+local, length, output.begin()+offset);
        offset += length;
    }
    std::fill(output.begin()+offset, output.end(), Material::air);
    if (edits_.empty()) return;
    Block block{column.center, first};
    for (auto& material : output) {
        if (const auto edit = edits_.find(block); edit != edits_.end()) material = edit->second;
        ++block.layer;
    }
}

void World::set(const Frame& column, std::int64_t layer, Material material) {
    if (get(column, layer) == material) return;
    const Block block{column.center, layer};
    if (material == generated(column, layer)) edits_.erase(block);
    else edits_.insert_or_assign(block, material);
    last_edited_column_ = column.center;
    ++revision_;
}

void World::restore(Edits edits) {
    edits_ = std::move(edits);
    last_edited_column_.reset();
    ++revision_;
}

}  // namespace hc
