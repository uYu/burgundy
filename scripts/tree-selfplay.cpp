// One isolated self-play game per process. All choices are legal-action indices.
// The sampler specifies maps and castle cells in initiative order. Replays use seat order.
#include "game.hpp"
#include "search.hpp"
#include <algorithm>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <string>

using namespace burgundy;

namespace {
int expansionTile(const Tile& t) {
    if (t.color == Color::Building && t.kind == WhiteCastle) return 0;
    if (t.color == Color::Building && t.kind == Crane) return 1;
    if (t.color == Color::Pasture && t.kind == Geese) return 2;
    if (t.color == Color::Knowledge && t.kind >= 27 && t.kind <= 29) return t.kind - 24;
    return -1;
}

void countTile(std::array<int, 6>& counts, const Tile& t) {
    int i = expansionTile(t);
    if (i >= 0) ++counts[i];
}

void catalog() {
    for (int m = 1; m <= boardCount; ++m) {
        const auto expert = expertCastleStarts(m);
        std::cout << boardLabel(m) << ' ' << expert[0] << ' ' << expert[1];
        for (int i = 0; i < 37; ++i)
            if (board(m)[i].color == Color::Castle) std::cout << ' ' << i;
        std::cout << '\n';
    }
}
}

int main(int argc, char** argv) try {
    if (argc == 2 && std::string(argv[1]) == "--catalog") { catalog(); return 0; }
    if (argc != 9) throw std::runtime_error("seed mask mapF mapS castleF castleS budgetMs deadline");
    const auto seed = std::stoul(argv[1]);
    const int mask = std::stoi(argv[2]);
    std::vector<int> maps{std::stoi(argv[3]), std::stoi(argv[4])};
    std::vector<int> castles{std::stoi(argv[5]), std::stoi(argv[6])};
    MctsBudget budget;
    budget.time = std::chrono::milliseconds(std::stoi(argv[7]));
    const double deadline = std::stod(argv[8]);
    if (seed > 0xffffffff || (mask != 0 && mask != 3) || budget.time.count() <= 0)
        throw std::runtime_error("invalid game configuration");
    // Initiative is drawn before assigning sites. Explicit cells preserve the RNG stream.
    const int first = newGame(2, seed, maps, castles, mask).active;
    if (first) { std::swap(maps[0], maps[1]); std::swap(castles[0], castles[1]); }
    State s = newGame(2, seed, maps, castles, mask);
    if (s.active != first) throw std::runtime_error("initiative mismatch");
    s.abilityModel = true; // also use the shipped B weights on unexpanded boards 1..9
    std::cout << "start " << first << std::endl;
    std::array<int, 6> offered{}, taken{}, built{};
    std::vector<int> history;
    int phase = 0;
    while (!s.finished) {
        const auto now = std::chrono::system_clock::now().time_since_epoch();
        if (std::chrono::duration<double>(now).count() >= deadline) return 0;
        if (history.size() > 2000 || !s.abilityModel) throw std::runtime_error("invalid state");
        if (phase != s.phase) {
            phase = s.phase;
            for (const auto& depot : s.depots)
                for (const auto& tile : depot) countTile(offered, tile);
        }
        RootTrialStats stats;
        const auto begin = std::chrono::steady_clock::now();
        const int index = choose_action(s, 2, budget, DuelSearch::CatBoost, &stats);
        const auto us = std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - begin).count();
        const auto move = legalActions(s).at(index);
        if (move.kind == Kind::Take || move.kind == Kind::Buy)
            countTile(taken, s.depots.at(move.depot).at(move.tile));
        if (move.kind == Kind::Place) countTile(built, s.players[s.active].storage.at(move.tile));
        history.push_back(index);
        burgundy::apply(s, move);
        std::cout << "step " << index << ' ' << stats.simulations << ' ' << us << ' '
                  << (s.phase - 1) * 5 + s.round << ' ' << s.players[0].score << ' '
                  << s.players[1].score << std::endl;
    }
    State replay = newGame(2, seed, maps, castles, mask);
    int rounds = 0;
    for (int index : history) {
        const int number = (replay.phase - 1) * 5 + replay.round;
        if (number != rounds && number != ++rounds) throw std::runtime_error("missing round");
        burgundy::apply(replay, legalActions(replay).at(index));
    }
    if (rounds != 25 || !replay.finished || replay.players[0].score != s.players[0].score ||
        replay.players[1].score != s.players[1].score || ranking(s) != ranking(replay))
        throw std::runtime_error("self-play replay mismatch");
    std::cout << "done " << ranking(s)[0];
    for (const auto& counts : {offered, taken, built})
        for (int n : counts) std::cout << ' ' << n;
    std::cout << std::endl;
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
