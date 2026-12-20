#pragma once

#include "data.hpp"
#include <array>
#include <cstdint>
#include <optional>
#include <random>
#include <string>
#include <vector>

namespace burgundy {

enum class Kind { Take, Place, Sell, Workers, Buy, Collect, Skip, End, Hire, Copy };
enum class Effect { None, Castle, Warehouse, Workshop, Church, Market, CityHall, Ship, WhiteCastle, Crane };

constexpr int goodsPerType = 7;

// Static geometry shared by move generation and evaluation. The least
// significant set bit is the first matching cell in normal board order.
using CellMask = std::uint64_t;
constexpr CellMask cellBit(int i) { return CellMask{1} << i; }

struct BoardIndex {
    struct Region {
        int head;
        Color color;
        // The radius-three board has diameter six. Include the region
        // itself so a partially filled region is always one step away.
        std::array<CellMask, 6> within;
    };
    std::array<CellMask, 6> colors{};
    std::array<int, 6> colorSize{};
    std::array<CellMask, 37> adjacent{}, region{};
    std::array<int, 37> head{}, size{};
    std::array<Color, 37> terrain{};
    std::vector<Region> groups; // in board order, once per region
};

const BoardIndex& boardIndex(int map);
inline int firstCell(CellMask mask) {
#if defined(__GNUC__) || defined(__clang__)
    return __builtin_ctzll(mask);
#else
    int i = 0;
    while (!(mask & cellBit(i))) ++i;
    return i;
#endif
}

struct Action {
    Kind kind = Kind::End;
    int die = -1;      // 0 or 1; -1 for an extra action, purchase or turn end
    int depot = -1;    // 0..5, or 6 for the black depot
    int tile = -1;     // depot/storage index, or the building kind for Copy
    int cell = -1;     // index on board()
    int discard = -1;  // full storage: which existing tile to replace
    int good = -1;     // 0..5 for Sell
    int mask = 0;      // Collect: bit set for each type of goods to load
    int depot2 = -1;   // optional neighbouring depot when using knowledge 5
    int workers = 0;   // workers spent adjusting a die or paying for knowledge 6
};

struct FinalPoints {
    int goods = 0, silver = 0, workers = 0, knowledge = 0;
    int total() const { return goods + silver + workers + knowledge; }
};

struct Player {
    int map = 1;                                   // internal id, use boardLabel for display
    std::array<std::optional<Tile>,37> estate{};
    std::vector<Tile> storage;
    std::array<int,6> goods{}, sold{}, bonuses{};  // bonus: 0=none, 1=large, 2=small
    std::array<bool,30> knowledge{};               // keyed by printed tile number
    std::array<int,2> dice{};                      // actual roll, even after use
    std::array<bool,2> used{};
    int workers = 0, silver = 1, score = 0, ships = 0, trackTie = 0;
    FinalPoints finalPoints{};                     // awarded once at the end
};

// One bit per board cell. All unused dice share the same available sites.
// Keep the index local to a position so direct edits to Player stay safe.
struct PlacementIndex {
    const BoardIndex& board;
    CellMask occupied = 0, open = 0;
    std::array<CellMask, Crane + 1> blockedCities{}; // keyed by building kind
    CellMask innRegions = 0;

    explicit PlacementIndex(const BoardIndex& geometry) : board(geometry) {}

    void add(int cell, const Tile& tile) {
        occupied |= cellBit(cell);
        open = (open | board.adjacent[cell]) & ~occupied;
        if (tile.color == Color::Building) blockedCities[tile.kind] |= board.region[cell];
        if (tile.color == Color::Inn) innRegions |= board.region[cell];
    }

    CellMask allowed(const Player& p, const Tile& tile) const {
        if (tile.color == Color::Inn) return ((cellBit(37) - 1) & ~innRegions);
        CellMask sites = board.colors[static_cast<int>(tile.color)];
        if (tile.color == Color::Building && !p.knowledge[1]) sites &= ~blockedCities[tile.kind];
        return sites;
    }
};

// Everything needed for deterministic actions, including settlement.
// Candidate moves and turn plans can copy this without cloning a random world.
struct PublicState {
    int expansions = 0;
    bool abilityModel = false; // Offline self-play and seat swaps can explicitly select B.
    std::vector<Player> players;
    int active = 0, phase = 1, round = 1, whiteDie = 1;
    bool finished = false, bought = false;        // silver purchase
    bool usedKnowledge6 = false;                  // separate once-per-turn building purchase
    bool replayClassic6 = false;                  // only while reading pre-update history
    Effect effect = Effect::None;
    std::array<std::vector<Tile>,7> depots;         // depot 6 is black
    std::array<std::array<int,6>,6> depotGoods{};   // [depot][goods type]
    std::vector<int> order;                        // frozen at start of current round
    int turnIndex = 0, trackClock = 0;
    std::array<int,6> bonusClaims{};
    std::array<int,5> phaseGoods{};                // all five face-up goods, 0..5
};

constexpr int knowledge6Cost = 2;

// Buying never consumes a die. A numbered depot and the black market
// have independent costs and limits, even when both offer the same building.
struct Purchases {
    bool silver, workers, classic;
    Purchases(const PublicState& s, int seat) {
        const auto& p = s.players[seat];
        silver = p.silver >= 2 && (s.active != seat || !s.bought);
        workers = !s.replayClassic6 && p.knowledge[6] && p.workers >= knowledge6Cost &&
                  (s.active != seat || !s.usedKnowledge6);
        classic = s.replayClassic6 && p.knowledge[6] && silver;
    }
    bool numbered() const { return workers || classic; }
    bool allows(int depot, const Tile& tile) const {
        return depot == 6 ? silver : classic || (workers && tile.color == Color::Building);
    }
    int workerCost(int depot) const { return depot < 6 && workers ? knowledge6Cost : 0; }
    bool available(const PublicState& s) const;
};

struct State : PublicState {
    std::array<std::vector<Tile>,7> bags;
    std::vector<int> goodsBag;                     // hidden, includes surplus box goods
    std::mt19937 rng;
};

// Per seat: a zero-based castle cell, -1 for default, or -2 for the expert pick (duels only).
State newGame(int count, std::uint32_t seed, const std::vector<int>& maps = {},
              const std::vector<int>& castles = {}, int expansions = 0);
std::vector<Action> legalActions(const PublicState& state);
// Replace the contents while reusing the caller's storage during rollouts.
void legalActions(const PublicState& state, std::vector<Action>& out);
// Use the active player's existing index when also evaluating the moves.
void legalActions(const PublicState& state, std::vector<Action>& out, const PlacementIndex& sites);
// Public placement and die-adjustment rules shared with the value estimator.
bool canPlaceTile(const Player& player, const Tile& tile, int cell);
int placementWorkerCost(const Player& player, int die, int cell);
int placementRollCost(const Player& player, int roll, int cell);
int saleWorkerCost(const Player& player, int die, int good);
int depotWorkerCost(const Player& player, int die, int depot);
struct PlacementPoints {
    int region = 0, colorBonus = 0, phaseBonus = 0;
};
struct ActionReport {
    PlacementPoints points{};
    int score = 0, silver = 0, workers = 0, ships = 0;
};
// Only apply a value from legalActions(state). Network/UI callers resolve an index first.
void apply(State& state, const Action& action, ActionReport* report = nullptr);
// Includes income, initiative and settlement. If true, a new round is
// pending. Call revealRound exactly once before continuing play, or discard
// the preview after evaluating it without the new market, goods and dice.
bool applyBeforeReveal(PublicState& state, const Action& action, ActionReport* report = nullptr);
void revealRound(State& state);
// Apply a Take or Buy without removing the supplied tile from its depot.
void receiveTile(PublicState& s, const Action& a, const Tile& tile);
// Apply only the deterministic action effects, before any turn or chance transition.
// End is a no-op here. Used on public copies for policy feature extraction.
PlacementPoints applyActionEffects(PublicState& state, const Action& action);
std::string actionLabel(const State& state, const Action& action);
using KnowledgeScores = std::array<int, std::tuple_size_v<decltype(Player::knowledge)>>;
FinalPoints endPoints(const Player& player, KnowledgeScores* scores = nullptr);
// For evaluators that have already counted the tiles on the estate.
FinalPoints endPoints(const Player& player, const BuildingCounts& buildings, int animalTypes,
                      KnowledgeScores* scores = nullptr);
std::vector<int> ranking(const PublicState& state);
std::vector<int> trackOrder(const PublicState& state);
const std::array<std::vector<int>,37>& neighbors();
const std::array<std::vector<int>,37>& regions(int map = 1);
}
