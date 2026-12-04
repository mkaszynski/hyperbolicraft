#pragma once

#include "game.hpp"

#include <filesystem>

namespace hc {

class WorldLock {
public:
    explicit WorldLock(const std::filesystem::path& path);
    ~WorldLock();
    WorldLock(const WorldLock&) = delete;
    WorldLock& operator=(const WorldLock&) = delete;

private:
    int handle_{-1};
};

Game load_game(const std::filesystem::path& path, std::uint64_t seed);
void save_game(const std::filesystem::path& path, const Game& game);

}  // namespace hc
