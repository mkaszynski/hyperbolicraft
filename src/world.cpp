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

constexpr std::int64_t sea_level = 8;
constexpr std::size_t max_chunks = 768;

std::uint64_t vertical_hash(std::uint64_t seed, std::int64_t y) {
    return mix(seed ^ mix(static_cast<std::uint64_t>(y)));
}

int signed_sample(std::uint64_t seed) {
    return static_cast<int>((mix(seed) >> 48) & 0xffffU) - 32768;
}

double smooth(double t) {
    return t*t*(3.0 - 2.0*t);
}

double vertical_noise(std::uint64_t seed, std::int64_t y, std::int64_t period) {
    auto band = y / period;
    auto remainder = y % period;
    if (remainder < 0) {
        --band;
        remainder += period;
    }
    return std::lerp(signed_sample(vertical_hash(seed, band)),
        signed_sample(vertical_hash(seed, band + 1)), smooth(static_cast<double>(remainder)/period)) / 32768.0;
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

World::Column& World::profile(const Frame& column) {
    if (auto found = profiles_.find(column.center); found != profiles_.end()) return found->second;
    if (profiles_.size() >= 4096) profiles_.clear();

    static const auto kernel = neighborhood(Frame{}, 4);
    std::int64_t moisture_sum = 0;
    std::int64_t temperature_sum = 0;
    int total_weight = 0;
    double hill = 0;
    double valley = 0;
    for (const auto& offset : kernel) {
        const Tile tile = column.transform(offset.frame.center);
        const auto key = TileHash{}(tile) ^ seed_;
        const auto relief = mix(key ^ 0xbb416417ULL);
        // The maximum of compact cones has a bounded slope across every
        // horizontal face, even when another hill becomes the highest.
        if (relief % 37 == 0) {
            hill = std::max(hill, 5.0 + (relief >> 32)%13*.25 - 2.0*offset.steps);
        }
        if (relief % 41 == 0) {
            valley = std::max(valley, 3.0 + (relief >> 32)%17*.25 - 1.75*offset.steps);
        }
        constexpr std::array weights{11, 9, 4, 2, 0};
        const int weight = weights[offset.steps];
        temperature_sum += weight * signed_sample(key ^ 0xf21aca32ULL);
        moisture_sum += weight * signed_sample(key ^ 0xcf41a614ULL);
        total_weight += weight;
    }
    const auto hash = TileHash{}(column.center) ^ seed_;
    const double denominator = total_weight * 32768.0;
    Column data;
    data.elevation = 11.0 + hill - .88*valley + 0.35*signed_sample(hash ^ 0x41deULL)/32768.0;
    data.temperature = temperature_sum/denominator;
    data.moisture = moisture_sum/denominator;
    data.noise_key = hash;
    for (int face = 0; face < 4; ++face) {
        data.neighbor_keys[face] = TileHash{}(column.across(face).center) ^ seed_;
    }
    // Keep summation order stable across rotated and reflected paths to the same tile.
    std::ranges::sort(data.neighbor_keys);
    return profiles_.emplace(column.center, data).first->second;
}

double World::density(const Column& column, std::int64_t layer) const {
    double coherent = 2.0*vertical_noise(column.noise_key, layer, 9);
    double cave_field = 3.0*vertical_noise(column.noise_key ^ 0x45c972ULL, layer, 5);
    double cave_gate = 2.0*vertical_noise(column.noise_key ^ 0xe732acULL, layer, 19);
    for (const auto key : column.neighbor_keys) {
        coherent += vertical_noise(key, layer, 9);
        cave_field += vertical_noise(key ^ 0x45c972ULL, layer, 5);
        cave_gate += vertical_noise(key ^ 0xe732acULL, layer, 19);
    }
    const double ground = column.elevation - static_cast<double>(layer) + 0.55*coherent
        + 0.45*vertical_noise(column.noise_key ^ 0x632c07ULL, layer, 4);
    const double cover = column.elevation - static_cast<double>(layer);
    if (cover > 2.0 && cave_gate > -0.35) {
        const double cave = (std::abs(cave_field) - 0.56)*4.5;
        return std::min(ground, std::max(cave, 3.0 - cover));
    }
    return ground;
}

double World::density(const Frame& column, std::int64_t layer) {
    return density(profile(column), layer);
}

std::int64_t World::surface(const Frame& column) {
    auto& info = profile(column);
    if (!info.found_surface) {
        const auto guide = static_cast<std::int64_t>(std::floor(info.elevation));
        auto layer = guide + 13;
        while (layer > guide - 28 && density(info, layer) <= 0) --layer;
        info.surface = layer;
        info.found_surface = true;
    }
    return info.surface;
}

Material World::base(const Frame& column, std::int64_t layer) {
    const auto& info = profile(column);
    if (layer > 64) return Material::air;
    const double value = density(info, layer);
    if (value <= 0) {
        return layer <= sea_level && layer > info.elevation - 4.5 ? Material::water : Material::air;
    }
    if (layer > -64 && density(info, layer + 1) <= 0) {
        if (layer <= sea_level || (layer <= sea_level + 3 && info.moisture < -0.08)) return Material::sand;
        if (layer >= 17 && info.temperature < -0.15) return Material::snow;
        if (layer > info.elevation - 6.0) return Material::grass;
    }
    if (layer > -64 && (density(info, layer + 1) <= 0 || density(info, layer + 2) <= 0)
        && layer > info.elevation - 7.0) return Material::dirt;

    const auto ore = vertical_hash(info.noise_key ^ 0x78b91ULL, layer);
    if (layer <= 7 && ore % 149 == 0) return Material::iron_ore;
    if (layer <= 13 && ore % 89 == 0) return Material::copper_ore;
    if (layer <= 15 && ore % 113 == 0) return Material::tin_ore;
    if (ore % 47 == 0) return Material::coal_ore;
    return Material::stone;
}

bool World::has_tree(const Frame& column, std::int64_t top) {
    const auto& info = profile(column);
    return top > sea_level + 1 && base(column, top) == Material::grass
        && mix(info.noise_key ^ 0x193cbaa7ULL) % 31 < (info.moisture > 0 ? 4U : 2U);
}

int World::tree_height(const Frame& column) const {
    return 3 + static_cast<int>(mix(TileHash{}(column.center) ^ seed_ ^ 0xbca1ULL) % 3);
}

Material World::decorate(const Frame& column, std::int64_t layer) {
    if (layer <= sea_level + 1 || layer > 58) return Material::air;
    const auto top = surface(column);
    if (layer > top && layer <= top + 6 && has_tree(column, top)) {
        const auto height = tree_height(column);
        if (layer <= top + height) {
            const double temperature = profile(column).temperature;
            return temperature < -0.07 ? Material::pine_wood
                : (temperature > 0.095 ? Material::jungle_wood : Material::wood);
        }
        if (layer == top + height + 1) return Material::leaves;
    }
    for (int face = 0; face < 4; ++face) {
        const auto neighbor = column.across(face);
        const auto origin_top = surface(neighbor);
        const auto height = tree_height(neighbor);
        if (layer >= origin_top + height - 1 && layer <= origin_top + height
            && has_tree(neighbor, origin_top)) return Material::leaves;
    }
    return Material::air;
}

Material World::get(const Frame& column, std::int64_t layer) {
    if (const auto edit = edits_.find({column.center, layer}); edit != edits_.end()) return edit->second;
    return generated(column, layer);
}

Material World::generated(const Frame& column, std::int64_t layer) {
    const auto band = slab_of(layer);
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
        Slab slab{};
        for (std::int64_t i = 0; i < slab_height; ++i) {
            const auto at = band*slab_height + i;
            auto material = base(column, at);
            if (material == Material::air) material = decorate(column, at);
            slab[static_cast<std::size_t>(i)] = material;
        }
        entry = chunk->second.columns.emplace(column.center, slab).first;
    }
    return entry->second[static_cast<std::size_t>(layer - band*slab_height)];
}

void World::set(const Frame& column, std::int64_t layer, Material material) {
    if (get(column, layer) == material) return;
    const Block block{column.center, layer};
    if (material == generated(column, layer)) edits_.erase(block);
    else edits_.insert_or_assign(block, material);
    ++revision_;
}

void World::restore(Edits edits) {
    edits_ = std::move(edits);
    ++revision_;
}

}  // namespace hc
