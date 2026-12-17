// Public tile masks used only to select holdout samples. A seat difference
// cannot tell whether both players have a copy of the same building.
#include "game.hpp"
#include "value_model.hpp"

#include <cstdint>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>

using namespace burgundy;

using Mask = std::uint64_t;
Mask face(const Tile& tile) {
    if (tile.color == Color::Knowledge) return Mask{1} << (tile.kind - 1);
    if (tile.color == Color::Building) return Mask{1} << (26 + tile.kind - 1);
    return 0;
}

int main() {
    std::ios::sync_with_stdio(false);
    std::uint32_t seed;
    int map, a, b, steps;
    while (std::cin >> seed >> map >> a >> b >> steps) {
        State s = newGame(2, seed, {map, map}, {a, b});
        std::ostringstream rows;
        rows << std::setprecision(10); // same precision as duel-tree-data.cpp
        int round = 0;
        for (int step = 0; step < steps; ++step) {
            const int current = 5 * (s.phase - 1) + s.round;
            if (current != round) {
                if (current != ++round) throw std::runtime_error("missing round");
                Mask market = 0, reserve = 0, built = 0;
                for (const auto& depot : s.depots)
                    for (const auto& tile : depot) market |= face(tile);
                for (const auto& p : s.players) {
                    for (const auto& tile : p.storage) reserve |= face(tile);
                    for (const auto& tile : p.estate) if (tile) built |= face(*tile);
                }
                rows << current << ' ' << market << ' ' << reserve << ' ' << built;
                // Check row alignment even if several games share a seed and score.
                const auto left = valueFeatures(s, 0), right = valueFeatures(s, 1);
                for (size_t j = 0; j < left.size(); ++j) rows << ' ' << left[j] - right[j];
                rows << '\n';
            }
            int action;
            if (!(std::cin >> action)) throw std::runtime_error("incomplete replay");
            burgundy::apply(s, legalActions(s).at(action));
        }
        if (!s.finished || round != 25) throw std::runtime_error("unfinished game");
        std::cout << s.players[0].score << ' ' << s.players[1].score << '\n' << rows.str();
    }
}
