#pragma once

#include "data.hpp"
#include <array>
#include <cstdint>
#include <optional>
#include <random>
#include <string>
#include <vector>

namespace burgundy {

enum class Kind { Take, Place, Sell, Workers, Buy, Collect, Skip, End };
enum class Effect { None, Castle, Warehouse, Workshop, Church, Market, CityHall, Ship };

struct Action {
    Kind kind = Kind::End;
    int die = -1;      // 0 or 1; -1 for an extra action, purchase or turn end
    int depot = -1;    // 0..5, or 6 for the black depot
    int tile = -1;     // index in depot for Take/Buy, or storage for Place
    int cell = -1;     // index on board()
    int discard = -1;  // full storage: which existing tile to replace
    int good = -1;     // 0..5 for Sell
    int mask = 0;      // Collect: bit set for each type of goods to load
    int depot2 = -1;   // optional neighbouring depot when using knowledge 5
    int workers = 0;   // workers spent adjusting a die
};

struct FinalPoints {
    int goods = 0, silver = 0, workers = 0, knowledge = 0;
    int total() const { return goods + silver + workers + knowledge; }
};

struct Player {
    int map = 1;                                   // original-edition duchy, 1..9
    std::array<std::optional<Tile>,37> estate{};
    std::vector<Tile> storage;
    std::array<int,6> goods{}, sold{}, bonuses{};  // bonus: 0=none, 1=large, 2=small
    std::array<bool,27> knowledge{};               // keyed by printed tile number
    std::array<int,2> dice{};                      // actual roll, even after use
    std::array<bool,2> used{};
    int workers = 0, silver = 1, score = 0, ships = 0, trackTie = 0;
    FinalPoints finalPoints{};                     // awarded once at the end
};

struct State {
    std::vector<Player> players;
    int active = 0, phase = 1, round = 1, whiteDie = 1;
    bool finished = false, bought = false;
    Effect effect = Effect::None;
    std::array<std::vector<Tile>,7> depots;         // depot 6 is black
    std::array<std::array<int,6>,6> depotGoods{};   // [depot][goods type]
    std::vector<int> order;                        // frozen at start of current round
    int turnIndex = 0, trackClock = 0;
    std::array<int,6> bonusClaims{};
    std::array<int,5> phaseGoods{};                // all five face-up goods, 0..5
    std::array<std::vector<Tile>,7> bags;
    std::vector<int> goodsBag;                     // hidden, includes surplus box goods
    std::mt19937 rng;
};

State newGame(int count, std::uint32_t seed, const std::vector<int>& maps = {},
              const std::vector<int>& castles = {});
std::vector<Action> legalActions(const State& state);
// Public placement and die-adjustment rules shared with the value estimator.
bool canPlaceTile(const Player& player, const Tile& tile, int cell);
int placementWorkerCost(const Player& player, int die, int cell);
int saleWorkerCost(const Player& player, int die, int good);
int depotWorkerCost(const Player& player, int die, int depot);
// Only apply a value from legalActions(state). Network/UI callers resolve an index first.
void apply(State& state, const Action& action);
struct PlacementPoints {
    int region = 0, colorBonus = 0;
};
// Apply only the deterministic action effects, before any turn or chance transition.
// End is a no-op here. Used on public copies for policy feature extraction.
PlacementPoints applyActionEffects(State& state, const Action& action);
std::string actionLabel(const State& state, const Action& action);
FinalPoints endPoints(const Player& player);
std::vector<int> ranking(const State& state);
std::vector<int> trackOrder(const State& state);
const std::array<std::vector<int>,37>& neighbors();
const std::array<std::vector<int>,37>& regions(int map = 1);
}
