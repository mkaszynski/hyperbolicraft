#include "save.hpp"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <fcntl.h>
#include <fstream>
#include <iomanip>
#include <numbers>
#include <stdexcept>
#include <string>
#include <sys/file.h>
#include <system_error>
#include <unistd.h>
#include <vector>

namespace hc {
namespace {

constexpr std::string_view signature = "HYPERBOLICRAFT";
constexpr unsigned save_version = 2;
constexpr std::uintmax_t max_bytes = 128U*1024U*1024U;
constexpr std::size_t max_edits = 1000000;
constexpr std::int64_t height_limit = std::int64_t{1} << 60;

void require(bool valid) {
    if (!valid) throw std::runtime_error("Invalid or unsupported Hyperbolicraft save");
}

void read_number(std::istream& stream, mpz_class& number) {
    std::string value;
    require(static_cast<bool>(stream >> value));
    require(value.size() <= 65536 && number.set_str(value, 10) == 0 && number.get_str() == value);
}

void read_tile(std::istream& stream, Tile& tile) {
    for (auto& coordinate : tile) {
        read_number(stream, coordinate.a);
        read_number(stream, coordinate.b);
    }
}

void write_tile(std::ostream& stream, const Tile& tile) {
    for (const auto& coordinate : tile) stream << coordinate.a << ' ' << coordinate.b << ' ';
}

bool less_tile(const Tile& a, const Tile& b) {
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (a[i].a != b[i].a) return a[i].a < b[i].a;
        if (a[i].b != b[i].b) return a[i].b < b[i].b;
    }
    return false;
}

void read_stack(std::istream& stream, Stack& stack) {
    unsigned item{};
    require(static_cast<bool>(stream >> item >> stack.count >> stack.wear));
    require(item < static_cast<unsigned>(Material::count));
    stack.item = static_cast<Material>(item);
    require(valid_stack(stack));
}

void write_stack(std::ostream& stream, Stack stack) {
    stream << static_cast<unsigned>(stack.item) << ' ' << stack.count << ' ' << stack.wear << '\n';
}

bool valid_pose(const Player& player) {
    if (player.feet.layer <= -height_limit || player.feet.layer >= height_limit
        || !(player.feet.fraction >= 0 && player.feet.fraction < 1)
        || !std::isfinite(player.pitch) || std::abs(player.pitch) > std::numbers::pi/2
        || !std::isfinite(player.vertical_speed) || std::abs(player.vertical_speed) > 36.1) return false;
    for (const auto& row : player.view) {
        for (double value : row) if (!std::isfinite(value) || std::abs(value) > 4) return false;
    }
    const auto product = compose(inverse(player.view), player.view);
    for (std::size_t y = 0; y < product.size(); ++y) {
        for (std::size_t x = 0; x < product[y].size(); ++x) {
            if (std::abs(product[y][x] - identity[y][x]) > 1e-7) return false;
        }
    }
    return player.view[0][0] >= 1.0-1e-8 && outside_face(
        {player.view[0][0], player.view[1][0], player.view[2][0]}) < 0;
}

void clear_legacy_spawn(Game& game) {
    auto& player = game.player;
    if (player.feet.layer > ground_layer+max_tree_height+1 || !game.intersects(player)) return;
    player.feet = {std::max(player.feet.layer, ground_layer+1), 0};
    for (int attempt = 0; attempt < 32 && game.intersects(player); ++attempt) ++player.feet.layer;
    if (game.intersects(player)) {
        const auto nearby = neighborhood(player.tile, 2);
        for (const auto& [block, material] : game.world.edits()) {
            if (solid(material) && std::ranges::any_of(nearby, [&](const auto& tile) {
                return tile.frame.center == block.tile;
            })) {
                player.feet.layer = std::max(player.feet.layer, block.layer+1);
            }
        }
    }
    player.vertical_speed = 0;
    player.grounded = false;
}

}  // namespace

WorldLock::WorldLock(const std::filesystem::path& path) {
    auto lock = std::filesystem::weakly_canonical(path);
    if (!lock.parent_path().empty()) std::filesystem::create_directories(lock.parent_path());
    lock += ".lock";
    handle_ = ::open(lock.c_str(), O_WRONLY | O_CREAT | O_CLOEXEC, 0600);
    if (handle_ < 0) throw std::system_error(errno, std::generic_category(), "Cannot open the world lock");
    if (::flock(handle_, LOCK_EX | LOCK_NB) != 0) {
        const auto error = errno;
        ::close(handle_);
        throw std::system_error(error, std::generic_category(), "This world is already open or could not be locked");
    }
}

WorldLock::~WorldLock() {
    if (handle_ >= 0) ::close(handle_);
}

Game load_game(const std::filesystem::path& path, std::uint64_t seed) {
    if (!std::filesystem::exists(path)) return Game(seed);
    require(std::filesystem::is_regular_file(path) && std::filesystem::file_size(path) <= max_bytes);
    std::ifstream input(path);
    input.imbue(std::locale::classic());
    std::string magic;
    unsigned version{};
    require(static_cast<bool>(input >> magic >> version >> seed) && magic == signature
        && (version == 1 || version == save_version));
    Game game(seed);
    auto& player = game.player;
    read_tile(input, player.tile.center);
    read_tile(input, player.tile.x);
    read_tile(input, player.tile.z);
    require(valid_frame(player.tile));

    require(static_cast<bool>(input >> player.feet.layer >> player.feet.fraction
        >> player.pitch >> player.vertical_speed >> player.grounded));
    for (auto& row : player.view) {
        for (double& value : row) require(static_cast<bool>(input >> value));
    }
    require(valid_pose(player));
    // A newer camera could save a pitch all the way to vertical.
    player.pitch = std::clamp(player.pitch, -pitch_limit, pitch_limit);

    auto& inventory = game.inventory;
    unsigned station{};
    require(static_cast<bool>(input >> inventory.selected >> station >> game.inventory_open));
    require(inventory.selected >= 0 && inventory.selected < 9 && station <= 2);
    inventory.station = static_cast<Station>(station);
    for (auto& stack : inventory.slots) read_stack(input, stack);
    for (std::size_t i = 0; i < inventory.grid.size(); ++i) {
        auto& stack = inventory.grid[i];
        read_stack(input, stack);
        const bool active = station == 1 || (station == 0 ? i < 5 && i%3 != 2 : i < 2);
        require(active || !stack.count);
    }
    read_stack(input, inventory.cursor);

    std::size_t count{};
    require(static_cast<bool>(input >> count) && count <= max_edits);
    Edits edits;
    for (std::size_t i = 0; i < count; ++i) {
        Block block;
        read_tile(input, block.tile);
        unsigned material{};
        require(static_cast<bool>(input >> block.layer >> material)
            && block.layer > -height_limit && block.layer < height_limit
            && material < static_cast<unsigned>(Material::count));
        const auto value = static_cast<Material>(material);
        require(value == Material::air || value == Material::water || placeable(value));
        require(edits.emplace(std::move(block), value).second);
    }
    input >> std::ws;
    require(input.peek() == std::char_traits<char>::eof());
    game.world.restore(std::move(edits));
    if (version == 1) clear_legacy_spawn(game);
    return game;
}

void save_game(const std::filesystem::path& path, const Game& game) {
    if (!path.parent_path().empty()) std::filesystem::create_directories(path.parent_path());
    auto staging = path;
    staging += ".tmp";
    std::ofstream stream(staging, std::ios::trunc);
    stream.imbue(std::locale::classic());
    stream.exceptions(std::ios::failbit | std::ios::badbit);
    stream << signature << ' ' << save_version << ' ' << game.world.seed() << '\n';
    const auto& player = game.player;
    for (const auto* tile : {&player.tile.center, &player.tile.x, &player.tile.z}) {
        write_tile(stream, *tile);
        stream << '\n';
    }
    stream << std::setprecision(17) << player.feet.layer << ' ' << player.feet.fraction << ' '
        << player.pitch << ' ' << player.vertical_speed << ' ' << player.grounded << '\n';
    for (const auto& row : player.view) {
        for (double value : row) stream << value << ' ';
        stream << '\n';
    }
    const auto& inventory = game.inventory;
    stream << inventory.selected << ' ' << static_cast<unsigned>(inventory.station)
        << ' ' << game.inventory_open << '\n';
    for (const auto& stack : inventory.slots) write_stack(stream, stack);
    for (const auto& stack : inventory.grid) write_stack(stream, stack);
    write_stack(stream, inventory.cursor);

    std::vector<const Edits::value_type*> order;
    order.reserve(game.world.edits().size());
    for (const auto& entry : game.world.edits()) order.push_back(&entry);
    if (order.size() > max_edits) throw std::runtime_error("Save contains too many edited blocks");
    std::ranges::sort(order, [](const auto* a, const auto* b) {
        if (a->first.tile == b->first.tile) return a->first.layer < b->first.layer;
        return less_tile(a->first.tile, b->first.tile);
    });
    stream << order.size() << '\n';
    for (const auto* entry : order) {
        write_tile(stream, entry->first.tile);
        stream << entry->first.layer << ' ' << static_cast<unsigned>(entry->second) << '\n';
    }
    stream.close();
    if (std::filesystem::file_size(staging) > max_bytes) throw std::runtime_error("Save exceeds its size limit");
    const int file = ::open(staging.c_str(), O_RDONLY | O_CLOEXEC);
    if (file < 0) throw std::system_error(errno, std::generic_category(), "Cannot reopen the staged save");
    const int result = ::fsync(file);
    const int sync_error = errno;
    ::close(file);
    if (result != 0) throw std::system_error(sync_error, std::generic_category(), "Cannot sync the staged save");
    std::filesystem::rename(staging, path);
}

}  // namespace hc
