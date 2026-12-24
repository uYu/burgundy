#include "search.hpp"
#include "duel_tree.hpp"
#include "game.hpp"
#include "value_model.hpp"

#include <algorithm>
#include <atomic>
#include <exception>
#include <mutex>
#include <thread>
#include <array>
#include <cmath>
#include <deque>
#include <limits>
#include <map>
#include <numeric>
#include <optional>
#include <queue>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace burgundy {
namespace {

constexpr double dieValue = 3.4;

struct Estate : PlacementIndex {
    using PlacementIndex::PlacementIndex;
    CellMask partial = 0; // one head bit per started, incomplete region
    std::array<int, 37> regionFill{};
    std::array<int, 6> colorCount{};
    BuildingCounts buildings{};
    int mines = 0;
    int species = 0;

    void add(int cell, const Tile& t) {
        ++colorCount[static_cast<int>(board.terrain[cell])];
        mines += t.color == Color::Mine;
        PlacementIndex::add(cell, t);
        const int head = board.head[cell];
        ++regionFill[head];
        if (regionFill[head] == board.size[cell]) partial &= ~cellBit(head);
        else partial |= cellBit(head);
        if (t.color == Color::Building) ++buildings[t.kind];
        if (t.color == Color::Pasture) species |= 1 << t.kind;
    }
};

Estate inspect(const Player& p) {
    Estate e{boardIndex(p.map)};
    for (int i = 0; i < 37; ++i)
        if (p.estate[i]) e.add(i, *p.estate[i]);
    return e;
}

int bitCount(int mask) {
    int count = 0;
    for (; mask; mask &= mask - 1) ++count;
    return count;
}

constexpr double regionValue(int filled, int size, int phase) {
    const int reward = size * (size + 1) / 2 + 2 * (6 - phase);
    if (filled == size) return reward;
    const double fraction = static_cast<double>(filled) / size;
    return 0.65 * reward * fraction * fraction;
}

struct RegionScore { double value, gain; };

constexpr RegionScore regionScore(int filled, int size, int phase) {
    const double value = regionValue(filled, size, phase);
    return {value, filled == size ? 0 : regionValue(filled + 1, size, phase) - value};
}

// The largest connected region across the nine boards has eight cells.
// Generate the table from the original formula, including the final step.
constexpr int maxRegionSize = 8;
constexpr auto regionScores = [] {
    using FillScores = std::array<RegionScore, maxRegionSize + 1>;
    std::array<std::array<FillScores, maxRegionSize + 1>, 6> result{};
    for (int phase = 1; phase <= 5; ++phase)
        for (int size = 1; size <= maxRegionSize; ++size)
            for (int filled = 0; filled <= size; ++filled)
                result[phase][size][filled] = regionScore(filled, size, phase);
    return result;
}();

RegionScore lookupRegion(int filled, int size, int phase) {
    if (size > maxRegionSize) return regionScore(filled, size, phase);
    return regionScores[phase][size][filled];
}

int remainingDice(const PublicState& s, int id) {
    if (id == s.active) {
        const auto& used = s.players[id].used;
        return !used[0] + !used[1];
    }
    const auto first = s.order.begin() + s.turnIndex + 1;
    return std::find(first, s.order.end(), id) != s.order.end() ? 2 : 0;
}

double knowledgeValue(const Player& p, const Estate& e, int id, double horizon) {
    if (scoringBuilding(id)) return 4 * e.buildings[scoringBuilding(id)] + 1.2 * horizon;
    if (id == 24) return 4 * bitCount(e.species) + 2 * horizon;
    if (id == 25) return std::accumulate(p.sold.begin(), p.sold.end(), 0) + 2 * horizon;
    if (id == 15)
        return 3 * std::count_if(p.sold.begin(), p.sold.end(), [](int n) { return n > 0; }) + 3 * horizon;
    if (id == 26)
        return 2 * std::count_if(p.bonuses.begin(), p.bonuses.end(), [](int n) { return n > 0; }) + 2 * horizon;
    if (id == 8 || id == 12) return 6.0 * horizon;
    if (id == 1) return 1.5 * horizon;
    return 3.5 * horizon;
}

double tileBenefit(const PublicState& s, const Player& p, const Estate& e, const Tile& t, double horizon) {
    switch (t.color) {
    case Color::Inn: return 0;
    case Color::Castle: return 5.2;
    case Color::Ship: return 2 + 3 * horizon;
    case Color::Mine: return (6 - s.phase) * (p.knowledge[2] ? 2.5 : 1.5);
    case Color::Pasture: return t.count + (p.knowledge[7] ? 1 : 0);
    case Color::Knowledge: return knowledgeValue(p, e, t.kind, horizon);
    case Color::Building:
        if (t.kind == Watchtower) return 4;
        if (t.kind == BoardingHouse) return p.workers < 3 ? 4 : 2.5;
        if (t.kind == Bank) return 3;
        if (t.kind == CityHall) return p.storage.size() > 1 ? 5 : 1;
        if (t.kind == Warehouse) return 1 + *std::max_element(p.goods.begin(), p.goods.end());
        return 4;
    }
    return 0;
}

struct Destination {
    int cell;
    double value;
};

// Reserve tiles can compete for the same space, and identical buildings for
// the same city. Entry zero means waiting for future expansion.
struct Destinations {
    std::array<Destination, 38> entries;
    int size = 0;
    const Destination* begin() const { return entries.data(); }
    const Destination* end() const { return begin() + size; }
    Destination top;
    void reset(double waiting) {
        entries[0] = top = {-1, waiting};
        size = 1;
    }
    void add(int cell, double value) {
        const bool better = value > top.value;
        top.cell = better ? cell : top.cell;
        top.value = better ? value : top.value;
        entries[size++] = {cell, value};
    }
};

// Only v0.6 rollouts look one placement beyond the open cells. If scoring
// an action crossed a phase boundary, the new market is not public yet.
enum class Links { None, Storage, Visible };

// Additional actions before the target can be placed: build from storage,
// or first acquire a visible connector. This is a cost estimate, not a roll
// prediction. The target itself cannot be a connector: it has no open site.
int connectorCost(const PublicState& s, const Player& p, const Estate& e, int target, Links links) {
    int best = 0;
    for (int i : neighbors()[target]) {
        if (!(e.open & cellBit(i))) continue;
        auto usable = [&](const Tile& t) { return e.allowed(p, t) & cellBit(i); };
        if (std::any_of(p.storage.begin(), p.storage.end(), usable)) return 1;
        if (links != Links::Visible || best) continue;
        for (int d = 0; d < 7; ++d) {
            if (d == 6 && (p.silver < 2 || (s.bought && s.round == 5))) continue;
            if (std::any_of(s.depots[d].begin(), s.depots[d].end(), usable)) {
                best = 2;
                break;
            }
        }
    }
    return best;
}

void destinations(const PublicState& s, const Player& p, const Estate& e, const Tile& t, double horizon,
                  Destinations& options, Links links = Links::None) {
    options.reset(0.65 * horizon);
    const double benefit = tileBenefit(s, p, e, t, horizon);
    auto siteValue = [&](int i) {
        const int size = e.board.size[i];
        const int filled = e.regionFill[e.board.head[i]];
        double gain = lookupRegion(filled, size, s.phase).gain;
        if (size < 8 && (t.color == Color::Inn || (e.innRegions & cellBit(i))))
            gain += (size + 1) * (filled + 1.0) / size;
        double animals = 0;
        if (t.color == Color::Pasture) {
            std::array<int, Geese + 1> herd{};
            for (int n : regions(p.map)[i]) {
                const auto& tile = p.estate[n];
                if (tile && tile->color == Color::Pasture) herd[tile->kind] += tile->count + p.knowledge[7];
            }
            animals = herd[Geese] + (t.kind == Geese ? *std::max_element(herd.begin(), herd.begin() + Geese)
                                                     : herd[t.kind]);
        }
        return 0.8 + 0.47 * (gain + benefit + animals);
    };
    const CellMask sites = e.allowed(p, t);
    for (CellMask mask = sites & e.open; mask; mask &= mask - 1) {
        const int i = firstCell(mask);
        options.add(i, siteValue(i));
    }
    if (links == Links::None || options.size != 1) return;
    for (CellMask mask = sites & ~e.occupied; mask; mask &= mask - 1) {
        const int i = firstCell(mask);
        const int cost = connectorCost(s, p, e, i, links);
        if (!cost) continue;
        // Discount the usual take-and-place pair by the extra actions. Retain
        // the target cell so two reserves cannot claim the same future site.
        const double delayed = siteValue(i) * 2.0 / (2 + cost);
        if (delayed > options.entries[0].value)
            options.add(i, delayed);
    }
}

using StockSites = std::array<const Destinations*, 3>;

double bestStock(const Player& p, const Estate& e, int diceLeft, const StockSites& options) {
    const auto firstChoice = options[0]->top;
    if (p.storage.size() == 1) return firstChoice.value;
    auto conflict = [&](Destination a, Destination b, int first, int second) {
        if (a.cell < 0 || b.cell < 0) return false;
        if (a.cell == b.cell) return true;
        const Tile& t = p.storage[first];
        if (t.color == Color::Inn && p.storage[second].color == Color::Inn)
            return e.board.head[a.cell] == e.board.head[b.cell];
        return !p.knowledge[1] && t.color == Color::Building && p.storage[second].color == Color::Building &&
               t.kind == p.storage[second].kind && e.board.head[a.cell] == e.board.head[b.cell];
    };
    // Retain both expressions even though a two-tile stock is equivalent
    // to adding a zero third tile mathematically. Rounding can differ.
    auto pairValue = [&](double a, double b) {
        return std::max(a, b) + 0.70 * (diceLeft >= 2 ? std::min(a, b) : 0);
    };
    auto tripleValue = [&](double a, double b, double c) {
        if (a < b) std::swap(a, b);
        if (b < c) std::swap(b, c);
        if (a < b) std::swap(a, b);
        return a + (diceLeft >= 2 ? 0.70 * b : 0) + (diceLeft >= 3 ? 0.45 * c : 0);
    };
    // The weighted score is monotone in every tile's value. Only search
    // combinations when the independent best sites cannot coexist.
    const auto secondChoice = options[1]->top;
    if (!conflict(firstChoice, secondChoice, 0, 1)) {
        if (p.storage.size() == 2) return pairValue(firstChoice.value, secondChoice.value);
        const auto thirdChoice = options[2]->top;
        if (!conflict(thirdChoice, firstChoice, 2, 0) && !conflict(thirdChoice, secondChoice, 2, 1))
            return tripleValue(firstChoice.value, secondChoice.value, thirdChoice.value);
    }
    // For a conflicting pair, at least one tile has to leave the
    // shared cell (or city). Keep the other at its best. A third tile
    // of another color can never conflict with either choice.
    auto pair = [&](int i, int j, double third) {
        auto score = [&](int fixed, int other) {
            const auto site = options[fixed]->top;
            double alternative = 0;
            for (const auto& d : *options[other])
                if (d.value > alternative && !conflict(d, site, other, fixed))
                    alternative = d.value;
            return p.storage.size() == 2 ? pairValue(site.value, alternative)
                                         : tripleValue(site.value, alternative, third);
        };
        return std::max(score(i, j), score(j, i));
    };
    if (p.storage.size() == 2) return pair(0, 1, 0);
    if (std::none_of(p.storage.begin(), p.storage.end(), [](const Tile& t){ return t.color == Color::Inn; })) {
        if (p.storage[0].color != p.storage[1].color) {
            if (p.storage[0].color == p.storage[2].color) return pair(0, 2, secondChoice.value);
            return pair(1, 2, firstChoice.value);
        }
        if (p.storage[0].color != p.storage[2].color) return pair(0, 1, options[2]->top.value);
    }
    // Three tiles of one color, or a wild inn, can compete for any of the sites.
    double best = 0;
    for (const auto& a : *options[0]) {
        for (const auto& b : *options[1]) {
            if (conflict(a, b, 0, 1)) continue;
            for (const auto& c : *options[2]) {
                if (conflict(c, a, 2, 0) || conflict(c, b, 2, 1)) continue;
                best = std::max(best, tripleValue(a.value, b.value, c.value));
            }
        }
    }
    return best;
}

double stockValue(const PublicState& s, const Player& p, const Estate& e, int diceLeft, double horizon, Links links) {
    if (p.storage.empty()) return 0;
    if (diceLeft < 2) links = Links::None;
    else if (links == Links::Visible && (diceLeft < 3 || (s.round == 5 && p.used[0] && p.used[1])))
        links = Links::Storage;
    std::array<Destinations, 3> options;
    for (std::size_t j = 0; j < p.storage.size(); ++j)
        destinations(s, p, e, p.storage[j], horizon, options[j], links);
    return bestStock(p, e, diceLeft, {&options[0], &options[1], &options[2]});
}

// All acquisitions at a position produce the same storage size. Without
// connectors only the remaining dice and Boarding House worker threshold
// can change a retained tile's destinations. Keep the incoming tile separate
// so all three discard choices can reuse it.
struct AcquisitionSites {
    std::array<Destinations, 3> retained;
    Destinations incoming;
    int dice = -1, depot = -1, tile = -1;
    bool lowWorkers = false;

    double evaluate(const PublicState& s, const Player& p, const Estate& e, const Action& a, int diceLeft, double horizon) {
        if (dice != diceLeft || lowWorkers != (p.workers < 3)) {
            dice = diceLeft;
            lowWorkers = p.workers < 3;
            for (auto& sites : retained) sites.size = 0;
            depot = -1;
        }
        const std::size_t added = a.discard < 0 ? p.storage.size() - 1 : a.discard;
        if (depot != a.depot || tile != a.tile) {
            depot = a.depot;
            tile = a.tile;
            incoming.size = 0;
            destinations(s, p, e, p.storage[added], horizon, incoming);
        }
        StockSites sites{};
        for (std::size_t j = 0; j < p.storage.size(); ++j) {
            if (j == added) sites[j] = &incoming;
            else {
                if (!retained[j].size) destinations(s, p, e, p.storage[j], horizon, retained[j]);
                sites[j] = &retained[j];
            }
        }
        return bestStock(p, e, diceLeft, sites);
    }
};

double effectValue(Effect effect) {
    switch (effect) {
    case Effect::None: return 0;
    case Effect::WhiteCastle: return 4.3;
    case Effect::Crane: return 4.8;
    case Effect::Castle: return 5.2;
    case Effect::CityHall: return 4.6;
    case Effect::Ship:
    case Effect::Warehouse: return 2.5;
    default: return 3.0;
    }
}

// Keep stock between the same two terms even when reusing a partial score.
// Moving it past the built-tile bonus can change floating-point tie breaks.
struct EstateScore {
    int diceLeft;
    double horizon, beforeStock, builtBonus;

    double withStock(const PublicState& s, int id, const Estate& e, Links links) const {
        double v = beforeStock;
        if (diceLeft > 0 || (id == s.active && (s.effect == Effect::Castle || s.effect == Effect::WhiteCastle || s.effect == Effect::CityHall)))
            v += stockValue(s, s.players[id], e, diceLeft, horizon, links);
        return v + builtBonus;
    }
};

// Discount by remaining dice (capped at three), player count and goods
// of the same type. Zero goods always contribute zero.
constexpr auto goodsValues = [] {
    using Quantities = std::array<double, goodsPerType + 1>;
    std::array<std::array<Quantities, 3>, 4> table{};
    for (int dice = 0; dice <= 3; ++dice)
        for (int players = 2; players <= 4; ++players)
            for (int n = 1; n <= goodsPerType; ++n)
                table[dice][players - 2][n] = ((n - 1) * 0.75 + 0.25) * (players - 1) * (dice / 3.0);
    return table;
}();

// Remaining dice put a free purchase, a mandatory bonus choice and a die action
// on the same scale. This also keeps comparisons consistent across round changes.
EstateScore scoreWithoutStock(const PublicState& s, int id, const Estate& e) {
    const Player& p = s.players[id];
    const int roundsLeft = 5 * (5 - s.phase) + 5 - s.round;
    const int diceLeft = roundsLeft * 2 + remainingDice(s, id);
    const double horizon = (diceLeft + 1) / 51.0;
    double v = p.score + endPoints(p, e.buildings, bitCount(e.species)).total() + diceLeft * dieValue;
    v += std::min(p.workers, 3) * (0.9 * std::min(1.0, diceLeft / 3.0));
    v += std::min(p.silver, 4) * (0.55 * std::min(1.0, diceLeft / 3.0));
    v += e.mines * (6 - s.phase) * (p.knowledge[2] ? 2.1 : 1.35);
    for (int k = 1; k <= 14; ++k)
        if (p.knowledge[k]) v += knowledgeValue(p, e, k, horizon);
    if (p.knowledge[27]) v += 2 * horizon;
    if (p.knowledge[28]) v += 2.5 * horizon;
    // Merge in cell order. A region's head can itself be open, in which
    // case the region comes first. Keep each addition for stable ties.
    CellMask open = e.open;
    for (CellMask mask = e.partial;; mask &= mask - 1) {
        // With no heads left, unsigned 0 - 1 includes all remaining sites.
        const CellMask headBit = mask & -mask;
        const CellMask earlier = open & (headBit - 1);
        open ^= earlier;
        for (CellMask cells = earlier; cells; cells &= cells - 1) v += 0.20 * horizon;
        if (!mask) break;
        const int i = firstCell(mask);
        v += lookupRegion(e.regionFill[i], e.board.size[i], s.phase).value * std::min(1.0, diceLeft / 4.0);
    }
    const auto& goods = goodsValues[std::min(diceLeft, 3)][s.players.size() - 2];
    for (int n : p.goods) v += goods[n];
    v += p.ships * 0.45 * horizon;
    if (s.active == id) v += effectValue(s.effect);
    const int built = std::accumulate(e.colorCount.begin(), e.colorCount.end(), 0);
    return {diceLeft, horizon, v, 1.25 * built * std::min(1.0, diceLeft / 8.0)};
}

double estateValue(const PublicState& s, int id, const Estate& e, Links links = Links::None) {
    return scoreWithoutStock(s, id, e).withStock(s, id, e, links);
}

double value(const PublicState& s, int id) {
    if (!s.finished) return estateValue(s, id, inspect(s.players[id]));
    if (s.players.size() == 2 && s.players[id].score != s.players[1 - id].score)
        return s.players[id].score - (s.players[id].score < s.players[1 - id].score ? 0.01 : 0.0);
    const auto places = ranking(s);
    return s.players[id].score - 0.01 * (std::find(places.begin(), places.end(), id) - places.begin());
}

double margin(const State& s, int actor) {
    double strongest = -std::numeric_limits<double>::infinity();
    for (int id = 0; id < static_cast<int>(s.players.size()); ++id)
        if (id != actor) strongest = std::max(strongest, value(s, id));
    return value(s, actor) - strongest;
}

std::uint32_t publicSeed(const State& s) {
    std::uint32_t h = 2166136261u;
    auto feed = [&](int n) { h = (h ^ static_cast<std::uint32_t>(n + 1)) * 16777619u; };
    feed(s.active); feed(s.phase); feed(s.round); feed(s.whiteDie); feed(static_cast<int>(s.effect));
    for (const Player& p : s.players) {
        if (p.map != 1) feed(p.map);
        feed(p.score); feed(p.workers); feed(p.silver); feed(p.dice[0]); feed(p.dice[1]);
        feed(p.used[0]); feed(p.used[1]);
        for (auto& cell : p.estate) feed(cell ? 1 + static_cast<int>(cell->color) * 32 + cell->kind : -1);
        for (const auto& t : p.storage) { feed(static_cast<int>(t.color)); feed(t.kind); feed(t.count); }
    }
    return h;
}

void canonicalizeSupply(State& s) {
    // The contents of each unplayed supply are deducible from the original
    // inventory and public reveals. Canonicalize before shuffling so a hidden
    // permutation (or the live RNG state) cannot influence the choice.
    for (auto& bag : s.bags) {
        std::sort(bag.begin(), bag.end(), [](const Tile& a, const Tile& b) {
            return std::tie(a.color, a.kind, a.count) < std::tie(b.color, b.kind, b.count);
        });
    }
    std::sort(s.goodsBag.begin(), s.goodsBag.end());
}

void shuffleWorld(State& s, std::uint32_t seed) {
    s.rng.seed(seed);
    for (auto& bag : s.bags) std::shuffle(bag.begin(), bag.end(), s.rng);
    std::shuffle(s.goodsBag.begin(), s.goodsBag.end(), s.rng);
}

State sampledWorld(State s, std::uint32_t seed) {
    canonicalizeSupply(s);
    shuffleWorld(s, seed);
    return s;
}

struct Candidate { int index; double score; };

// A normal turn change leaves the actor's total remaining dice unchanged:
// zero this round plus two next round becomes two this round. No new dice
// faces are needed, so stop before rolling.
template<class Emit>
void scoreActions(const PublicState& s, const std::vector<Action>& actions, PublicState& next,
                  const Estate& estate, Emit emit, Links links = Links::None, bool uniqueDice = false) {
    const Player& actor = s.players[s.active];
    if (s.effect == Effect::Crane || (s.round == 5 && s.turnIndex + 1 == static_cast<int>(s.players.size()) &&
        (actor.used[0] || actor.used[1]))) {
        // Include phase income and settlement, but stop before revealing
        // the next market and dice. This score reads neither of them.
        for (int i = 0; i < static_cast<int>(actions.size()); ++i) {
            next = s;
            applyBeforeReveal(next, actions[i]);
            const auto visible = next.phase != s.phase && links == Links::Visible ? Links::Storage : links;
            if (next.finished) emit(i, value(next, s.active));
            else if (actions[i].kind == Kind::Place) {
                Estate placed = estate;
                placed.add(actions[i].cell, actor.storage[actions[i].tile]);
                emit(i, estateValue(next, s.active, placed, visible));
            } else emit(i, estateValue(next, s.active, estate, visible));
        }
        return;
    }

    if (links == Links::None) {
        // The one-step evaluator only needs the acting player and the public
        // fields used by deterministic actions. Take/Buy read the live offer
        // directly. No candidate here reveals a market or advances the turn.
        next.active = s.active;
        next.players.resize(s.players.size());
        next.players[s.active] = actor;
        next.phase = s.phase;
        next.round = s.round;
        next.effect = s.effect;
        next.bought = s.bought;
        next.usedKnowledge6 = s.usedKnowledge6;
        next.finished = false;
        next.bonusClaims = s.bonusClaims;
        next.trackClock = s.trackClock;
        if (s.effect == Effect::Ship) next.depotGoods = s.depotGoods;
    } else next = s;
    // Full move lists generate die 0 first. Keep all indices when scoring
    // caller-supplied subsets, which can contain only the second die.
    const bool doubles = uniqueDice && !actor.used[0] && !actor.used[1] && actor.dice[0] == actor.dice[1];
    // In this position, takes with the same worker cost spend the same
    // number of dice. Keep worker and silver purchases separate. Only stock evaluation
    // depends on the particular tile, discard and remaining market.
    std::array<std::optional<EstateScore>, 4> takes; // circular die distance 0..3
    std::array<std::optional<EstateScore>, 2> buys;
    AcquisitionSites sites;
    for (int i = 0; i < static_cast<int>(actions.size()); ++i) {
        const Action& a = actions[i];
        if (doubles && a.die == 1) continue;
        auto& current = next.players[s.active];
        if (a.kind == Kind::Take || a.kind == Kind::Buy) {
            auto& base = a.kind == Kind::Buy ? buys[a.workers != 0] : takes[a.workers];
            if (links == Links::None)
                receiveTile(next, a, s.depots[a.depot][a.tile]);
            else
                applyActionEffects(next, a);
            if (!base) base = scoreWithoutStock(next, s.active, estate);
            if (links == Links::None && base->diceLeft > 0) {
                const double stock = sites.evaluate(next, current, estate, a, base->diceLeft, base->horizon);
                emit(i, base->beforeStock + stock + base->builtBonus);
            } else emit(i, base->withStock(next, s.active, estate, links));
            if (links != Links::None) next.depots[a.depot] = s.depots[a.depot];
            next.bought = s.bought;
            next.usedKnowledge6 = s.usedKnowledge6;
            if (a.discard >= 0) current.storage[a.discard] = actor.storage[a.discard];
            else current.storage.pop_back();
        } else {
            applyActionEffects(next, a);
            if (a.kind == Kind::Place) {
                Estate placed = estate;
                placed.add(a.cell, actor.storage[a.tile]);
                emit(i, estateValue(next, s.active, placed, links));
                next.bonusClaims = s.bonusClaims;
                next.trackClock = s.trackClock;
                current = actor;
            } else {
                emit(i, estateValue(next, s.active, estate, links));
                if (a.kind == Kind::Collect) {
                    next.depotGoods = s.depotGoods;
                    current.goods = actor.goods;
                } else if (a.kind == Kind::Sell) {
                    current.score = actor.score;
                    current.goods[a.good] = actor.goods[a.good];
                    current.sold[a.good] = actor.sold[a.good];
                }
            }
        }
        current.used = actor.used;
        current.workers = actor.workers;
        current.silver = actor.silver;
        next.effect = s.effect;
    }
}

bool sameTile(const Tile& a, const Tile& b) {
    return std::tie(a.color, a.kind, a.count) == std::tie(b.color, b.kind, b.count);
}

// Identical copies in one depot or reserve are generated in slot order.
// Keep the first copy without changing any public move indices.
std::pair<int, int> firstTileSlots(const PublicState& s, const Action& a) {
    auto first = [](const std::vector<Tile>& tiles, int slot) {
        for (int i = 0; i < slot; ++i)
            if (sameTile(tiles[i], tiles[slot])) return i;
        return slot;
    };
    if (a.tile <= 0 && a.discard <= 0) return {a.tile, a.discard};
    const auto& storage = s.players[s.active].storage;
    if (a.kind == Kind::Take || a.kind == Kind::Buy)
        return {first(s.depots[a.depot], a.tile), first(storage, a.discard)};
    if (a.kind == Kind::Place) return {first(storage, a.tile), a.discard};
    return {a.tile, a.discard};
}

std::vector<Candidate> choices(const PublicState& s, const std::vector<Action>& actions, PublicState& scratch,
                               bool uniqueDice = false, bool mergeTiles = false) {
    std::vector<Candidate> result;
    result.reserve(actions.size());
    scoreActions(s, actions, scratch, inspect(s.players[s.active]), [&](int i, double score) {
        if (mergeTiles) {
            const Action& a = actions[i];
            if (firstTileSlots(s, a) != std::pair{a.tile, a.discard}) return;
        }
        result.push_back({i, score});
    }, Links::None, uniqueDice);
    std::stable_sort(result.begin(), result.end(), [](const Candidate& a, const Candidate& b) { return a.score > b.score; });
    return result;
}

int greedyAction(const PublicState& state, const std::vector<Action>& legal, DuelSearch version, PublicState& scratch,
                 const Estate& estate, bool uniqueDice = true) {
    if (legal.size() == 1) return 0;
    Candidate best{-1, -std::numeric_limits<double>::infinity()};
    const bool reserves = version == DuelSearch::V0_6 && state.players.size() == 2;
    scoreActions(state, legal, scratch, estate, [&](int i, double score) {
        if (score > best.score) best = {i, score};
    }, reserves ? Links::Visible : Links::None, uniqueDice);
    return best.index;
}

bool interchangeable(const Action& a, const Action& b, const State& s) {
    const auto& dice = s.players[s.active].dice;
    const bool sameDie = a.die == b.die || (a.die >= 0 && b.die >= 0 && dice[a.die] == dice[b.die]);
    return sameDie && std::tie(a.kind, a.depot, a.tile, a.cell, a.discard, a.good, a.mask, a.depot2) ==
                      std::tie(b.kind, b.depot, b.tile, b.cell, b.discard, b.good, b.mask, b.depot2);
}

// The beam planner and the first rollout after a reveal use the full move list.
// Attach their choice to the surviving tree edge, even if they used another copy.
int representativeMove(const State& s, const std::vector<Action>& legal, int index) {
    const auto& move = legal.at(index);
    const auto& p = s.players[s.active];
    const bool secondDouble = move.die == 1 && !p.used[0] && p.dice[0] == p.dice[1];
    const auto slots = firstTileSlots(s, move);
    if (!secondDouble && slots == std::pair{move.tile, move.discard}) return index;
    Action target = move;
    std::tie(target.tile, target.discard) = slots;
    for (int i = 0; i < index; ++i)
        if (target.workers == legal[i].workers && interchangeable(target, legal[i], s)) return i;
    throw std::logic_error("missing equivalent tile action");
}

// Complete turns, including purchases and all immediate effects, so both short
// and long action chains are measured at the same decision horizon.
double simulateTurn(State s, const Action& first, bool learnedValue) {
    const int actor = s.active, phase = s.phase, round = s.round;
    Action a = first;
    for (int steps = 0; steps < 64; ++steps) {
        apply(s, a);
        if (s.finished || s.active != actor || s.phase != phase || s.round != round) break;
        auto legal = legalActions(s);
        if (legal.empty()) break;
        a = legal[heuristicFirstAction(s, legal)];
    }
    const double baseline = margin(s, actor);
    if (!learnedValue || s.finished) return baseline;
    // The fast policy uses half the learned correction at a turn boundary.
    return 0.5 * baseline + 0.5 * predictedFinalMargin(s, actor);
}

// Only the final round is deterministic. Consecutive actions, purchases and
// bonuses keep the same maximizing/minimizing player until apply changes seats.
struct FinalRound {
    using Clock = std::chrono::steady_clock;
    Clock::time_point deadline;
    int root;
    int nodes = 0;

    // Keep parent moves and state alive while a deeper frame is created.
    // Siblings share capacity only. Each child still starts from its parent.
    struct Frame { std::vector<Action> moves; PublicState next; };
    std::deque<Frame> frames{};

    int bestMove(const PublicState& s) {
        int pick = -1;
        return solve(s, std::numeric_limits<int>::min(), std::numeric_limits<int>::max(), &pick) ? pick : -1;
    }

    std::optional<int> solve(const PublicState& s, int alpha, int beta, int* pick = nullptr, std::size_t depth = 0) {
        if ((nodes++ % 64 == 0) && Clock::now() >= deadline) return std::nullopt;
        if (s.finished) {
            const int diff = s.players[root].score - s.players[1 - root].score;
            if (diff != 0) return 2 * diff;
            return ranking(s).front() == root ? 1 : -1;
        }
        if (depth == frames.size()) frames.emplace_back();
        auto& [moves, next] = frames[depth];
        legalActions(s, moves);
        const auto& p = s.players[s.active];
        const bool doubles = !p.used[0] && !p.used[1] && p.dice[0] == p.dice[1];
        const bool maximize = s.active == root;
        int best = maximize ? std::numeric_limits<int>::min() : std::numeric_limits<int>::max();
        // Try scoring moves first. Keep blocking moves even when they do not
        // score directly: taking the opponent's only tile can decide the game.
        for (Kind kind : {Kind::Place, Kind::Collect, Kind::Sell, Kind::End, Kind::Workers,
                          Kind::Skip, Kind::Take, Kind::Buy, Kind::Copy, Kind::Hire}) {
            for (int i = 0; i < static_cast<int>(moves.size()); ++i) {
                const Action& a = moves[i];
                if (a.kind != kind || (doubles && a.die == 1)) continue;
                // No opponent remains to block. Ending beats buying a useless
                // tile, and recruiting beats using the last die to take one.
                if (kind == Kind::Hire && (p.workers >= 3 || (p.used[0] && p.used[1] && s.effect == Effect::None))) continue;
                if (kind == Kind::Buy && p.used[0] && p.used[1] && s.turnIndex == 1) continue;
                if (kind == Kind::Take && s.turnIndex == 1 && (p.used[0] || p.used[1]) && a.die >= 0) continue;
                next = s;
                applyBeforeReveal(next, a); // no more reveals in the final round
                const auto result = solve(next, alpha, beta, nullptr, depth + 1);
                if (!result) return std::nullopt;
                if (maximize ? *result > best : *result < best) {
                    best = *result;
                    if (pick) *pick = i;
                }
                if (maximize) alpha = std::max(alpha, best);
                else beta = std::min(beta, best);
                if (alpha >= beta) return best;
            }
        }
        return best;
    }
};

// Within one turn the opponent is unchanged. Compare public results, ignoring
// the order of equivalent reserve slots and the order of the two actions.
bool sameTurnPosition(const PublicState& a, const PublicState& b) {
    const auto& p = a.players[a.active];
    const auto& q = b.players[b.active];
    if (a.effect != b.effect || a.bought != b.bought || a.usedKnowledge6 != b.usedKnowledge6 ||
        p.used != q.used || p.goods != q.goods ||
        p.sold != q.sold || p.score != q.score || p.workers != q.workers || p.silver != q.silver ||
        a.depotGoods != b.depotGoods || !std::is_permutation(p.storage.begin(), p.storage.end(),
                                                           q.storage.begin(), q.storage.end(), sameTile)) return false;
    for (int i = 0; i < 37; ++i) {
        if (bool(p.estate[i]) != bool(q.estate[i])) return false;
        if (p.estate[i] && !sameTile(*p.estate[i], *q.estate[i])) return false;
    }
    for (int d = 0; d < 7; ++d)
        if (!std::equal(a.depots[d].begin(), a.depots[d].end(), b.depots[d].begin(), b.depots[d].end(), sameTile))
            return false;
    return true;
}

// A wildcard can fill one missing site of any color. Supply bounds
// are evaluated independently for each unfinished region.
void countSupply(std::array<int, 6>& counts, const Tile& tile) {
    if (tile.color == Color::Inn) {
        for (auto& n : counts) ++n;
    } else ++counts[static_cast<int>(tile.color)];
}

double routeValue(const PublicState& s, const Player& p, const Estate& e, std::array<int, 6> supplyLeft);
std::array<int, 6> remainingSupply(const State& world, const PublicState& position);

enum class TurnPolicy { Basic, Routes, Reserves };

struct TurnPlan {
    std::vector<int> moves; // legal indices at successive public positions
    double score;
};

// Per search, retain the allocations for both beam layers and scoring.
// Only the live prefix of each layer belongs to the current turn.
struct TurnPlanner {
    struct Line { PublicState state; int first; std::vector<int> moves; };
    struct Step { int parent, first, index; Action action; double score; };
    std::vector<Line> lines, next;
    std::vector<Step> steps;
    std::vector<Action> follow;
    PublicState scratch;

    int plan(const State& s, const std::vector<Action>& legal, int width, TurnPolicy policy,
             PublicState* beforeEnd = nullptr, std::vector<TurnPlan>* plans = nullptr);
};

// Keep the best partial lines at each depth. Apply only public effects so the
// planning copy can always choose End (even if the real engine auto-ends).
// Completed lines compete on their final value, regardless of chain length.
int TurnPlanner::plan(const State& s, const std::vector<Action>& legal, int width, TurnPolicy policy,
                      PublicState* beforeEnd, std::vector<TurnPlan>* plans) {
    // A wide replan may be followed by many narrow rollouts. Keep both
    // layers' buffers and only use the live prefix for the current width.
    if (static_cast<int>(lines.size()) < width) {
        lines.resize(width);
        next.resize(width);
    }
    // Snapshot before writing the winning line back to the caller, which may pass &s.
    lines[0].state = s;
    lines[0].first = -1;
    if (plans) {
        lines[0].moves.clear();
        plans->clear();
    }
    int count = 1;
    Candidate best{-1, -std::numeric_limits<double>::infinity()};
    while (count) {
        steps.clear();
        for (int j = 0; j < count; ++j) {
            const auto& line = lines[j];
            const auto& state = line.state;
            const auto& p = state.players[state.active];
            const Estate estate = inspect(p);
            if (line.first >= 0) legalActions(state, follow, estate);
            const auto& moves = line.first < 0 ? legal : follow;
            scoreActions(state, moves, scratch, estate, [&](int i, double score) {
                const Action& move = moves[i];
                const int first = line.first < 0 ? i : line.first;
                if (move.kind == Kind::End) {
                    // Compare the routes opened by the whole chain, before
                    // revealing any future dice or market tiles.
                    if (policy == TurnPolicy::Routes && !(state.phase == 5 && state.round == 5))
                        score += routeValue(state, p, estate, remainingSupply(s, state));
                    if (score > best.score) {
                        best = {first, score};
                        if (beforeEnd) *beforeEnd = state;
                    }
                    if (plans) {
                        plans->push_back({line.moves, score});
                        // The planner delays auto-end. Only record a real End
                        // if it was selected explicitly (e.g. declined a buy).
                        if (line.first < 0 || moves.size() > 1) plans->back().moves.push_back(i);
                    }
                } else {
                    steps.push_back({j, first, i, move, score});
                }
            }, policy == TurnPolicy::Reserves ? Links::Visible : Links::None, true);
        }
        count = 0;
        auto admit = [&](const Step& step) {
            auto& child = next[count];
            child.state = lines[step.parent].state;
            applyActionEffects(child.state, step.action);
            if (std::any_of(next.begin(), next.begin() + count, [&](const Line& other) {
                return sameTurnPosition(child.state, other.state);
            })) return;
            child.first = step.first;
            if (plans) {
                child.moves = lines[step.parent].moves;
                child.moves.push_back(step.index);
            }
            ++count;
        };
        // The common two-line rollout needs just two *distinct* states.
        // Strict comparisons keep the insertion order of equal scores.
        // If the runner-up is a duplicate, resume the full stable scan.
        if (width == 2 && steps.size() > 2) {
            const Step* first = &steps[0];
            const Step* second = &steps[1];
            if (second->score > first->score) std::swap(first, second);
            for (std::size_t i = 2; i < steps.size(); ++i) {
                const auto* candidate = &steps[i];
                if (candidate->score > first->score) {
                    second = first;
                    first = candidate;
                } else if (candidate->score > second->score) second = candidate;
            }
            admit(*first);
            admit(*second);
        }
        if (count < width) {
            std::stable_sort(steps.begin(), steps.end(), [](const Step& a, const Step& b) {
                return a.score > b.score;
            });
            for (std::size_t i = count ? 2 : 0; i < steps.size(); ++i) {
                admit(steps[i]);
                if (count == width) break;
            }
        }
        lines.swap(next);
    }
    if (plans) {
        std::stable_sort(plans->begin(), plans->end(), [](const TurnPlan& a, const TurnPlan& b) {
            return a.score > b.score;
        });
        if (static_cast<int>(plans->size()) > width) plans->resize(width);
    }
    return best.index;
}

bool freshTurn(const State& s) {
    const auto& used = s.players[s.active].used;
    return !used[0] && !used[1] && !s.bought && !s.usedKnowledge6 && s.effect == Effect::None;
}

// A path already identifies the previous public position and the action taken.
// Only a round change can add different observations after that same action.
// Keep the order within depots: action.tile addresses a slot in that order.
using Reveal = std::vector<std::uint8_t>;

Reveal revealedAfter(const State& s, int phase, int round) {
    Reveal reveal;
    if (phase == s.phase && round == s.round) return reveal;
    reveal.reserve(1 + 2 * s.players.size());
    reveal.push_back(s.whiteDie);
    for (const Player& p : s.players)
        reveal.insert(reveal.end(), p.dice.begin(), p.dice.end());
    if (phase != s.phase) {
        reveal.insert(reveal.end(), s.phaseGoods.begin(), s.phaseGoods.end());
        for (const auto& depot : s.depots) {
            reveal.push_back(depot.size());
            for (const Tile& t : depot) {
                reveal.push_back(static_cast<int>(t.color));
                reveal.push_back(t.kind);
                reveal.push_back(t.count);
            }
        }
    }
    return reveal;
}

struct ParallelNode;
struct RevealPool;
struct Outcome {
    ParallelNode* sharedChild = nullptr;
    bool building = false;
    std::size_t child = 0; // tree index zero is reserved for the root
    int firstMove = -1;
    double firstTotal = 0;
    double shortLead = 0; // public projection after the second round, before any further play
    std::vector<int> firstTurn;
};

struct Edge {
    RevealPool* sharedPool = nullptr;
    int pending = 0;
    Action action;
    int legalIndex;
    int visits = 0;
    int pool = -1; // index survives a reallocation when widening a turn node
    int turnTier = 0;
    bool turnSelected = false; // Exclude credit assigned by an earlier rollout
    double total = 0; // margin for the player making this decision
    std::map<Reveal, Outcome> outcomes;
    std::vector<int> turn;

    Edge(const Action& action, int index) : action(action), legalIndex(index) {}
};

struct InformationSet {
    int visits = 0;
    int tried = 0;
    std::vector<Edge> edges;
};

// Default two-player CatBoost only. All workers visit the same nodes.
// Each worker owns a nonmoving arena and scratch state, retained until all join.
struct ParallelNode : InformationSet {
    std::atomic_flag busy = ATOMIC_FLAG_INIT;
    void lock() {
        int spins = 0;
        while (busy.test_and_set(std::memory_order_acquire)) {
            if (++spins == 64) {
                std::this_thread::yield();
                spins = 0;
            }
        }
    }
    void unlock() { busy.clear(std::memory_order_release); }
};

// Progressively widen the chance outcomes of a single action. Each
// draw has its own weight, even when two draws give the same public result.
// Revisit the least used draw, breaking ties by age, never by its payoff.
struct RevealPool {
    struct Draw {
        std::uint32_t seed;
        int uses, last;
        bool operator<(const Draw& other) const {
            return std::tie(uses, last) > std::tie(other.uses, other.last);
        }
    };
    std::priority_queue<Draw> draws;

    std::optional<std::uint32_t> revisit(int visit, std::uint32_t fresh, const DuelTuning* tuning,
                                         bool distant) {
        // Periodically sample independently, even on frequently visited paths.
        if (tuning) {
            const int interval = distant ? 8 : tuning->freshEvery;
            if (visit % interval == 0) return std::nullopt;
            visit -= visit / interval;
        }
        // Beyond the first new roll, layered search grows each pool more
        // slowly (sqrt(n)/4 instead of sqrt(n)/2), without capping its size.
        const std::uint64_t count = draws.size();
        const bool grow = tuning
            ? count < static_cast<unsigned>(distant ? 2 : tuning->minReveals) ||
              (distant ? 16 : 4) * count * count < static_cast<unsigned>(visit)
            : count * count < 8ULL * visit;
        if (grow) {
            draws.push({fresh, 1, visit});
            return std::nullopt;
        }
        const auto draw = draws.top();
        draws.pop();
        draws.push({draw.seed, draw.uses + 1, visit});
        return draw.seed;
    }
};

void expand(InformationSet& node, const State& s, const std::vector<Action>& legal, PublicState& scratch,
            bool mergeTiles) {
    if (legal.size() == 1) {
        node.edges.emplace_back(legal.front(), 0);
        return;
    }
    const auto candidates = choices(s, legal, scratch, true, mergeTiles);
    node.edges.reserve(candidates.size());
    for (const Candidate& c : candidates)
        node.edges.emplace_back(legal[c.index], c.index);
}

constexpr int turnBeamTier(int visit) {
    return visit >= 512 ? 3 : visit >= 128 ? 2 : visit >= 32 ? 1 : 0;
}
static_assert(turnBeamTier(31) == 0 && turnBeamTier(32) == 1 &&
              turnBeamTier(127) == 1 && turnBeamTier(128) == 2 &&
              turnBeamTier(511) == 2 && turnBeamTier(512) == 3);

// A wider beam may reorder or omit earlier plans. Append new complete lines
// without changing existing visits, outcomes or the first rollout's credit.
void expandTurns(InformationSet& node, const State& s, const std::vector<Action>& legal,
                 TurnPlanner& planner, const std::vector<int>& prior = {}, FutureTurns mode = FutureTurns::Off,
                 int fixedWidth = 4) {
    const bool adaptive = mode == FutureTurns::Adaptive;
    const int tier = adaptive ? turnBeamTier(node.visits + 1) : 0;
    const int width = mode == FutureTurns::Off ? 6 : adaptive ? 4 << tier : fixedWidth;
    std::vector<TurnPlan> plans;
    planner.plan(s, legal, width, TurnPolicy::Basic, nullptr, &plans);
    if (!prior.empty() && std::none_of(plans.begin(), plans.end(),
            [&](const TurnPlan& plan) { return plan.moves == prior; })) {
        if (adaptive && static_cast<int>(plans.size()) == width) plans.pop_back();
        plans.push_back({prior, 0});
    }
    node.edges.reserve(adaptive ? width : plans.size());
    for (auto& plan : plans) {
        if (tier && std::any_of(node.edges.begin(), node.edges.end(),
                               [&](const Edge& e) { return e.turn == plan.moves; })) continue;
        const int first = plan.moves.front();
        node.edges.emplace_back(legal[first], first);
        node.edges.back().turn = std::move(plan.moves);
        node.edges.back().turnTier = tier;
        if (adaptive && static_cast<int>(node.edges.size()) == width) break;
    }
}

Edge& selectUct(InformationSet& node, int width, double exploration) {
    Edge* best = &node.edges.front();
    double bestScore = -std::numeric_limits<double>::infinity();
    for (int i = 0; i < width; ++i) {
        Edge& e = node.edges[i];
        if (!e.visits) return e;
        const double score = e.total / e.visits + exploration / std::sqrt(e.visits);
        if (score > bestScore) {
            bestScore = score;
            best = &e;
        }
    }
    return *best;
}

Edge& selectEdge(InformationSet& node, double widening = 1.5, double uct = 5.0, bool fullBeam = false) {
    // Introduce further moves as evidence accumulates, including moves that
    // started below the heuristic shortlist.
    int width = static_cast<int>(node.edges.size());
    if (!fullBeam) width = std::min(width, 2 + static_cast<int>(widening * std::sqrt(node.visits)));
    return selectUct(node, width, uct * std::sqrt(std::log1p(node.visits)));
}

Edge& pureUct(InformationSet& node) {
    // Values are in victory points. Use the original root constant everywhere.
    return selectUct(node, static_cast<int>(node.edges.size()), 5.0 * std::sqrt(std::log(std::max(1, node.visits))));
}

std::array<double, 4> leafMargins(const State& state, bool learnedValue) {
    if (learnedValue && !state.finished) {
        const double lead = predictedFinalMargin(state, 0);
        return {lead, -lead, 0, 0};
    }
    const int players = static_cast<int>(state.players.size());
    std::array<double, 4> values{}, margins{};
    for (int i = 0; i < players; ++i) values[i] = value(state, i);
    for (int i = 0; i < players; ++i) {
        double rival = -std::numeric_limits<double>::infinity();
        for (int j = 0; j < players; ++j)
            if (j != i) rival = std::max(rival, values[j]);
        margins[i] = values[i] - rival;
    }
    return margins;
}

// Extra value at a two-player round boundary. Both dice pairs and the market
// are public here. Keep these terms out of the shared value-training baseline.
struct DuelOutlook {
    double bonus = 0;
    double bestOffer = 0;
    int depot = -1, tile = -1;
};

// Second place reduces the prize from five to two. Knowledge 26 adds
// two points for either rank.
int remainingPrize(const PublicState& s, const Player& p, int color) {
    if (s.bonusClaims[color] >= 2) return 0;
    return (s.bonusClaims[color] == 0 ? 5 : 2) + 2 * p.knowledge[26];
}

DuelOutlook outlook(const State& s, int id, const Estate& e) {
    const Player& p = s.players[id];
    const int diceLeft = 2 * ((5 - s.phase) * 5 + 6 - s.round);
    const double horizon = (diceLeft + 1) / 51.0;
    std::array<int, 6> missing{};
    for (int c = 0; c < 6; ++c) missing[c] = e.board.colorSize[c] - e.colorCount[c];

    DuelOutlook result;
    auto prize = [&](int color) { return remainingPrize(s, p, color); };
    for (int c = 0; c < 6; ++c) {
        if (missing[c] == 1) result.bonus += 0.33 * prize(c);
        if (missing[c] == 2 && diceLeft >= 4) result.bonus += 0.12 * prize(c);
    }

    // endPoints already scores installed knowledge. Count only the marginal
    // payoff of one more matching building, new species or sale.
    auto synergy = [&](const Tile& t) {
        if (t.color == Color::Building) {
            if (p.knowledge[29] && (t.kind == WhiteCastle || t.kind == Crane)) return 4;
            for (int k = 16; k <= 23; ++k)
                if (p.knowledge[k] && (scoringBuilding(k) == t.kind || t.kind == Crane)) return 4;
        }
        if (t.color == Color::Pasture && p.knowledge[24] && !(e.species & (1 << t.kind))) return 4;
        return 0;
    };
    for (int g = 0; g < 6; ++g) {
        if (!p.goods[g]) continue;
        if (p.knowledge[15] && !p.sold[g]) result.bonus += 1.5;
        if (p.knowledge[25]) result.bonus += 0.5 * p.goods[g];
    }

    // Price a reserve by the cost of actually placing it on this roll.
    // A market tile also needs a reachable depot and a separate placement die.
    const Purchases purchases(s, id);
    auto opportunity = [&](const Tile& t, int depot) {
        Destinations sites;
        destinations(s, p, e, t, horizon, sites);
        const int benefit = synergy(t);
        const bool buy = depot >= 0 && purchases.allows(depot, t);
        double best = 0, base = 0;
        for (auto site : sites) {
            if (site.cell < 0) continue;
            const int c = static_cast<int>(e.board.terrain[site.cell]);
            const double extra = 0.47 * (benefit + (missing[c] == 1 ? prize(c) : 0));
            base = std::max(base, site.value);
            for (int die : {0, 1}) {
                const int cost = placementWorkerCost(p, die, site.cell);
                if (cost > p.workers) continue;
                if (depot < 0) best = std::max(best, site.value + extra - 0.6 * cost);
                else {
                    if (buy) {
                        const int total = cost + purchases.workerCost(depot);
                        if (total <= p.workers)
                            best = std::max(best, site.value + extra - 0.6 * total - (depot == 6 ? 1.0 : 0.0));
                    }
                    if (depot < 6) {
                        const int total = cost + depotWorkerCost(p, 1 - die, depot);
                        if (total <= p.workers) best = std::max(best, site.value + extra - 0.6 * total);
                    }
                }
            }
        }
        if (depot < 0) {
            // The baseline already credits the best site without checking dice.
            result.bonus += (best - base) * (diceLeft == 2 ? 0.8 : 0.35);
        }
        return best;
    };
    for (const Tile& t : p.storage) opportunity(t, -1);
    for (int d = 0; d < 7; ++d) {
        for (int i = 0; i < static_cast<int>(s.depots[d].size()); ++i) {
            const double gain = opportunity(s.depots[d][i], d);
            if (gain > result.bestOffer) {
                result.bestOffer = gain;
                result.depot = d;
                result.tile = i;
            }
        }
    }
    return result;
}

double strategicLead(const State& s, const Estate& left, const Estate& right) {
    const auto first = outlook(s, s.active, s.active == 0 ? left : right);
    const auto second = outlook(s, 1 - s.active, s.active == 0 ? right : left);
    // Acting first is most valuable on a fresh market or when both players
    // can take and build the same high-value tile.
    const bool contested = first.depot >= 0 && first.depot == second.depot && first.tile == second.tile;
    const double initiative = (s.round == 1 ? 1.5 : 0.5) +
        (contested ? 0.35 * std::min(first.bestOffer, second.bestOffer) : 0.0);
    const double lead = first.bonus - second.bonus + 0.4 * (first.bestOffer - second.bestOffer) + initiative;
    return s.active == 0 ? lead : -lead;
}

// A partially filled region already borders the estate. For an untouched
// region count the connectors to its nearest cell, then all missing cells.
int routeCost(const BoardIndex::Region& group, const Estate& e, int missing) {
    for (CellMask layer : group.within) {
        if (layer & e.occupied) break;
        ++missing;
    }
    return missing;
}

// Shortest expansion routes from the current estate. Only score a region
// once, even if there are several ways to enter it. No map-specific priorities.
double routeValue(const PublicState& s, const Player& p, const Estate& e, std::array<int, 6> supplyLeft) {
    if (!e.occupied) return 0;
    for (const auto& t : p.storage) countSupply(supplyLeft, t);
    const int rounds = 5 * (5 - s.phase) + 6 - s.round;
    double result = 0;
    for (const auto& group : e.board.groups) {
        const int size = e.board.size[group.head];
        const int filled = e.regionFill[group.head];
        const int missing = size - filled;
        if (!missing) continue;
        const int cost = routeCost(group, e, missing);
        // One placement per round is a pace estimate, not a legality test.
        // Discount the partial credit already present in estateValue.
        const double feasible = missing > supplyLeft[static_cast<int>(group.color)]
            ? 0.0 : std::min(1.0, static_cast<double>(rounds) / cost);
        const double partial = lookupRegion(filled, size, s.phase).value;
        result -= (1 - feasible) * partial * std::min(1.0, rounds / 2.0);
        const double gain = lookupRegion(size, size, s.phase).value - partial;
        result += feasible * 0.20 * gain / (cost * cost);
    }
    return result;
}

std::array<int, 6> remainingSupply(const State& world, const PublicState& position) {
    // An upper bound from the public inventory, independent of bag order.
    std::array<int, 6> available{};
    for (const auto& depot : position.depots)
        for (const auto& t : depot) countSupply(available, t);
    if (position.phase < 5)
        for (const auto& bag : world.bags)
            for (const auto& t : bag) countSupply(available, t);
    return available;
}

using DuelEstates = std::array<Estate, 2>;

DuelEstates inspectDuel(const State& s) {
    return {inspect(s.players[0]), inspect(s.players[1])};
}

// At a fresh round, estimate additional opportunities beyond
// endPoints and outlook, using the same public supply bound as routeValue.
double knowledgeOutlook(const PublicState& s, const Player& p, const Estate& e, std::array<int, 6> supplyLeft) {
    const int rounds = 5 * (5 - s.phase) + 6 - s.round;
    for (const Tile& t : p.storage) countSupply(supplyLeft, t);
    auto capacity = [&](Color color) {
        const int c = static_cast<int>(color);
        return std::min(supplyLeft[c], e.board.colorSize[c] - e.colorCount[c]);
    };

    // Keep feasible color races (including knowledge 26) competitive with
    // long-term scoring tiles. Together with outlook the weights for one,
    // two and three remaining sites are 0.65, 0.32 and 0.10 respectively.
    constexpr double extraCredit[]{0, 0.32, 0.20, 0.10};
    double value = 0;
    for (int c = 0; c < 6; ++c) {
        const int missing = e.board.colorSize[c] - e.colorCount[c];
        if (missing <= 0 || missing > 3 || missing > supplyLeft[c] || missing > rounds) continue;
        value += extraCredit[missing] * remainingPrize(s, p, c);
    }

    // Estimated pace per remaining round, discounted for competing actions.
    auto growth = [&](int k) -> double {
        if (k == 15 || k == 25) {
            const int ships = std::min(capacity(Color::Ship), rounds);
            if (!ships) return 0;
            if (k == 25) return std::min(0.29 * rounds, 2.0 * ships);
            // outlook already credits half the reward for unsold types on hand.
            double missing = 0;
            for (int i = 0; i < 6; ++i)
                if (!p.sold[i]) missing += p.goods[i] ? 0.5 : 1;
            return 3 * std::min({missing, 0.15 * rounds, 1.5 * ships});
        }
        if (k == 24) {
            int species = e.species;
            for (const auto& t : p.storage)
                if (t.color == Color::Pasture) species |= 1 << t.kind;
            const int count = bitCount(e.species);
            const int limit = std::min(4 + int(bool(s.expansions & NewTiles)) - count, capacity(Color::Pasture));
            return 4 * std::min<double>(limit, (bitCount(species) - count) * 0.5 + rounds * 0.11);
        }
        // A matching building in reserve is more promising than a future
        // draw, but both require a city that can still accept this kind.
        const Tile building{Color::Building, scoringBuilding(k)};
        if (!capacity(Color::Building) || !(e.allowed(p, building) & ~e.occupied)) return 0;
        for (const auto& t : p.storage)
            if (t.color == Color::Building && t.kind == building.kind) return 2.0;
        return 0.07 * rounds;
    };
    for (int k = 15; k <= 25; ++k)
        if (p.knowledge[k]) value += growth(k);

    if (p.knowledge[29]) value += growth(29);
    // Only the best reserve gets credit. Several tiles may need the same
    // yellow site, and a disconnected site needs another placement first.
    if (capacity(Color::Knowledge)) {
        double best = 0;
        for (const auto& t : p.storage)
            if (t.color == Color::Knowledge && ((t.kind >= 15 && t.kind <= 25) || t.kind == 29))
                best = std::max(best, growth(t.kind));
        const bool open = e.open & e.board.colors[static_cast<int>(Color::Knowledge)];
        value += (open ? 0.5 : std::min(0.35, (rounds - 1) * 0.1)) * best;
    }
    return value;
}

// v0.9 estimates opportunities beyond the explicit rollout. Add only a
// correction to the shared baseline, which already values built tiles,
// reserves and unspent resources. Their usefulness changes as time runs out.
double futureValue(const State& s, int id, const Estate& e, std::array<int, 6> available) {
    const Player& p = s.players[id];
    const int rounds = 5 * (5 - s.phase) + 6 - s.round;
    const double early = std::min(1.0, (rounds - 1) / 15.0);
    double v = 0.55 * knowledgeOutlook(s, p, e, available);
    v += 1.4 * (s.active == id) + 2.4 * early * p.ships;
    v += early * (1.35 * std::min(4, p.silver) + 0.3 * std::min(p.workers, 5));
    const int built = std::accumulate(e.colorCount.begin(), e.colorCount.end(), 0);
    v += std::min(1.0, (rounds - 1) / 8.0) * (1.75 * p.storage.size() - 0.8 * built);

    // One placement per remaining round. A 0/1 knapsack makes unfinished
    // regions compete for this budget. Price each at its earliest completion
    // phase, net of existing partial credit. Routes may share connectors in
    // actual play, and the public supply bound is only checked per region.
    for (const auto& t : p.storage) countSupply(available, t);
    std::array<double, 26> best{};
    for (const auto& group : e.board.groups) {
        const int size = e.board.size[group.head];
        const int filled = e.regionFill[group.head];
        const int missing = size - filled;
        if (!missing || missing > available[static_cast<int>(group.color)]) continue;
        const int cost = routeCost(group, e, missing);
        if (cost > rounds) continue;
        const int phase = s.phase + (s.round + cost - 2) / 5;
        const double gain = lookupRegion(size, size, phase).value - lookupRegion(filled, size, s.phase).value;
        // Single-step completions already receive substantial routeValue.
        const double weight = cost == 1 ? 0.10 : cost == 2 ? 0.16 : cost == 3 ? 0.12 : 0.04;
        for (int n = rounds; n >= cost; --n)
            best[n] = std::max(best[n], best[n - cost] + weight * gain);
    }
    return v + best[rounds];
}

double scoreProjection(const State& s, const DuelEstates& estates, DuelSearch version) {
    const auto available = remainingSupply(s, s);
    const auto& left = estates[0];
    const auto& right = estates[1];
    double lead = estateValue(s, 0, left) - estateValue(s, 1, right) + strategicLead(s, left, right)
        + routeValue(s, s.players[0], left, available) - routeValue(s, s.players[1], right, available);
    if (usesPlanningValue(version))
        lead += futureValue(s, 0, left, available) - futureValue(s, 1, right, available);
    if (version == DuelSearch::CatBoost) lead += duelTreeCorrection(s, lead);
    if (version == DuelSearch::V0_8)
        lead += knowledgeOutlook(s, s.players[0], left, available) - knowledgeOutlook(s, s.players[1], right, available);
    return lead;
}

// A completed terrain cannot accept another tile. Keep disconnected sites,
// blocked cities that knowledge 1 may reopen, and wildcard inns. Only the
// evaluator sees this view. Restore every slot before play resumes so legal
// discard indices and the effects of taking a contested tile stay intact.
bool terrainFull(const Estate& estate, const Tile& tile) {
    return tile.color != Color::Inn &&
           !(estate.board.colors[static_cast<int>(tile.color)] & ~estate.occupied);
}

struct ProjectedStock {
    std::vector<Tile>& stock;
    std::array<Tile, 3> saved;
    std::size_t count = 0;

    ProjectedStock(Player& p, const Estate& estate) : stock(p.storage) {
        auto completed = [&](const Tile& t) { return terrainFull(estate, t); };
        auto first = std::find_if(stock.begin(), stock.end(), completed);
        if (first == stock.end()) return;
        count = stock.size();
        std::copy(stock.begin(), stock.end(), saved.begin());
        stock.erase(std::remove_if(first, stock.end(), completed), stock.end());
    }

    ~ProjectedStock() {
        // Erasing preserved the original capacity.
        if (count) stock.assign(saved.begin(), saved.begin() + count);
    }
};

double projectedLead(State& s, const DuelEstates& estates, DuelSearch version) {
    if (version != DuelSearch::CatBoost) return scoreProjection(s, estates, version);
    ProjectedStock left(s.players[0], estates[0]), right(s.players[1], estates[1]);
    return scoreProjection(s, estates, version);
}

bool recruitmentOpensSite(const Player& p, const Estate& estate) {
    if (p.workers >= 3) return false; // maximum circular die adjustment
    const int after = p.workers + (p.knowledge[14] ? 4 : 2);
    for (const auto& tile : p.storage) {
        for (CellMask sites = estate.open & estate.allowed(p, tile); sites; sites &= sites - 1) {
            for (int die : {0, 1}) {
                const int cost = placementWorkerCost(p, die, firstCell(sites));
                if (cost > p.workers && cost <= after) return true;
            }
        }
    }
    return false;
}

// Rollout only, at the start of the last player's final turn. Keep the
// greedy line and compare complete alternatives after actual settlement.
void checkFinalTurn(PublicState& s, const Estate& estate, PublicState& scratch,
                    std::vector<Action>& moves, RootTrialStats* stats) {
    const int seat = s.active;
    const auto& p = s.players[seat];
    Candidate best{-1, -std::numeric_limits<double>::infinity()}, withoutBuy = best;
    scoreActions(s, moves, scratch, estate, [&](int i, double score) {
        if (score > best.score) best = {i, score};
        if (moves[i].kind != Kind::Buy && score > withoutBuy.score) withoutBuy = {i, score};
    }, Links::None, true);

    // Save by value before reusing the move buffer. Recruiting can leave
    // either die for the placement. Doubles only need one such line.
    const Action first = moves[best.index];
    std::array<Action, 3> alternatives;
    int count = 0;
    if (first.kind == Kind::Buy) alternatives[count++] = moves[withoutBuy.index];
    if (recruitmentOpensSite(p, estate)) {
        for (const Action& a : moves)
            if (a.kind == Kind::Workers && (a.die == 0 || p.dice[0] != p.dice[1]) &&
                !(count && alternatives[0].kind == Kind::Workers && alternatives[0].die == a.die))
                alternatives[count++] = a;
    }

    auto finish = [&](PublicState& line, const Action& start, bool avoidBuy) {
        applyBeforeReveal(line, start);
        while (!line.finished) {
            const auto& player = line.players[seat];
            const bool spent = player.used[0] && player.used[1];
            if (spent && line.effect == Effect::None) {
                applyBeforeReveal(line, Action{Kind::End});
                break;
            }
            const auto sites = inspect(player);
            legalActions(line, moves, sites);
            // There is no one left to block. A tile acquired with the last
            // die (or after it) cannot be placed. Recruiting or skipping is safe.
            const bool noTake = spent || (line.effect == Effect::None && (player.used[0] || player.used[1]));
            if (noTake || avoidBuy)
                moves.erase(std::remove_if(moves.begin(), moves.end(), [&](const Action& a) {
                    return (noTake && a.kind == Kind::Take) || (avoidBuy && a.kind == Kind::Buy);
                }), moves.end());
            const int pick = greedyAction(line, moves, DuelSearch::CatBoost, scratch, sites);
            applyBeforeReveal(line, moves[pick]);
        }
    };
    if (!count) {
        finish(s, first, false);
        return;
    }
    if (stats) ++stats->lastTurnChecks;
    PublicState trial = s, winner = s;
    finish(winner, first, false);
    const double original = value(winner, seat);
    double high = original;
    for (int i = 0; i < count; ++i) {
        if (i) trial = s;
        finish(trial, alternatives[i], true);
        const double score = value(trial, seat);
        if (score > high) {
            high = score;
            std::swap(winner, trial);
        }
    }
    if (stats && high > original) ++stats->lastTurnImprovements;
    s = std::move(winner);
}

// A placement is the sole action that changes the board. The two indexes
// also serve the final evaluation unless the game has already settled.
void playRounds(State& s, int rounds, DuelSearch version, PublicState& scratch, std::vector<Action>& moves,
                DuelEstates& estates, bool checkLast = false, RootTrialStats* stats = nullptr) {
    while (!s.finished && rounds > 0) {
        const int round = s.round;
        auto& estate = estates[s.active];
        legalActions(s, moves, estate);
        if (checkLast && s.phase == 5 && s.round == 5 && s.turnIndex == 1 && freshTurn(s)) {
            checkFinalTurn(s, estate, scratch, moves, stats);
            return;
        }
        const auto& a = moves[greedyAction(s, moves, version, scratch, estate)];
        if (a.kind == Kind::Place) estate.add(a.cell, s.players[s.active].storage[a.tile]);
        apply(s, a);
        if (s.round != round) --rounds;
    }
}

bool lessVisited(const Edge& a, const Edge& b) {
    return std::tie(a.visits, a.total) < std::tie(b.visits, b.total);
}

const Edge* runnerUp(const std::vector<Edge>& edges, const Edge& winner) {
    const Edge* other = nullptr;
    for (const Edge& e : edges)
        if (&e != &winner && (!other || lessVisited(*other, e))) other = &e;
    return other;
}

const InformationSet* knownChild(const Edge& edge, const std::deque<InformationSet>& tree) {
    const auto next = edge.outcomes.find(Reveal{});
    if (next != edge.outcomes.end() && next->second.sharedChild) return next->second.sharedChild;
    if (next == edge.outcomes.end() || !next->second.child) return nullptr;
    return &tree[next->second.child];
}

// If the planned next action throws away this purchase, the only benefit
// could be removing it from supply. Keep that option for a contested tile.
int skipWastedBuy(const State& root, const std::vector<Action>& legal, const Edge& choice,
                  const std::deque<InformationSet>& tree, bool compareMargins) {
    const Action& buy = choice.action;
    const auto& p = root.players[root.active];
    if (buy.kind != Kind::Buy || (p.used[0] && p.used[1]) || p.storage.size() < 2)
        return choice.legalIndex;
    const auto* child = knownChild(choice, tree);
    if (!child) return choice.legalIndex;
    const Tile& bought = root.depots[buy.depot][buy.tile];
    if (!terrainFull(inspect(root.players[1 - root.active]), bought)) return choice.legalIndex;

    const int slot = buy.discard < 0 ? static_cast<int>(p.storage.size()) : buy.discard;
    auto throwsAway = [&](const Action& a) {
        return a.kind == Kind::Take && a.discard >= 0 &&
               (a.discard == slot || sameTile(p.storage[a.discard], bought));
    };
    const auto& moves = child->edges;
    const Edge* reply = &*std::max_element(moves.begin(), moves.end(), lessVisited);
    if (!throwsAway(reply->action)) {
        // A fresh search after buying can reverse a close choice. When
        // scoring to settlement, saving two silver covers a one-point gap
        // with a point to spare. Never substitute a different reviewed line.
        if (!compareMargins || buy.workers) return choice.legalIndex;
        const Edge* other = runnerUp(moves, *reply);
        if (!other || other->visits < 64 || !throwsAway(other->action) ||
            reply->total / reply->visits - other->total / other->visits > 1)
            return choice.legalIndex;
        reply = other;
    }
    const Action& take = reply->action;
    // Knowledge 6 can buy from a numbered depot, shifting the next tile.
    const int tile = take.tile + int(take.depot == buy.depot && take.tile >= buy.tile);
    for (int i = 0; i < static_cast<int>(legal.size()); ++i) {
        const auto& a = legal[i];
        if (a.kind == Kind::Take && a.die == take.die && a.workers == take.workers &&
            a.depot == take.depot && a.discard == buy.discard &&
            sameTile(root.depots[a.depot][a.tile], root.depots[take.depot][tile])) return i;
    }
    return choice.legalIndex;
}

// Freeze both players' most visited replies up to (but excluding) the next
// dice roll. Do not compare a partially explored line with a complete one.
bool finishKnownRound(PublicState& s, const Edge* edge, const std::deque<InformationSet>& tree) {
    while (!applyBeforeReveal(s, edge->action)) {
        const auto* child = knownChild(*edge, tree);
        if (!child) return false;
        edge = &*std::max_element(child->edges.begin(), child->edges.end(), lessVisited);
    }
    return true;
}

// Evaluate just one challenger on fresh paired draws. Replaying the tree's
// reveal pools would give each action a different, adaptively sampled roll.
const Edge& reviewWins(const State& root, const std::deque<InformationSet>& tree, const Edge& winner,
                       const Edge& other, std::mt19937& random, int pairs,
                       FinalRound::Clock::time_point deadline, RootTrialStats* stats) {
    State base = root, trial = root;
    if (!finishKnownRound(base, &winner, tree) || !finishKnownRound(trial, &other, tree))
        return winner;

    State s;
    PublicState scratch;
    std::vector<Action> moves;
    auto wins = [&](const State& line, std::uint32_t seed) -> std::optional<bool> {
        if (FinalRound::Clock::now() >= deadline) return std::nullopt;
        s = line;
        // Phase five has no further markets. Only revealRound consumes RNG.
        s.rng.seed(seed);
        revealRound(s);
        if (s.round == 5) {
            // The sign alone decides the winner, including tie breaks.
            FinalRound solver{deadline, root.active};
            const auto result = solver.solve(s, -1, 1);
            if (!result) return std::nullopt;
            return *result > 0;
        }
        auto estates = inspectDuel(s);
        playRounds(s, 6 - s.round, DuelSearch::CatBoost, scratch, moves, estates);
        return leafMargins(s, false)[root.active] > 0;
    };
    int completed = 0, gained = 0, lost = 0;
    for (; completed < pairs; ++completed) {
        const auto seed = random();
        const auto a = wins(base, seed);
        if (!a) break;
        const auto b = wins(trial, seed);
        if (!b) break;
        gained += *b && !*a;
        lost += *a && !*b;
    }
    if (stats) {
        stats->challenger = other.legalIndex;
        stats->pairedWorlds = completed;
        stats->winsGained = gained;
        stats->winsLost = lost;
        stats->simulations += 2 * completed;
        stats->simulatedPhaseEnds += 2 * completed;
        // Each independent continuation adds zero actions inside the tree.
        stats->nextRoundDepthCounts[0] += 2 * completed;
        stats->turnDepthCounts[0] += 2 * completed;
        stats->nextRoundTurnDepthCounts[0] += 2 * completed;
    }
    // Heuristic paired noise guard. A tie, a sweep by both lines, or too
    // little evidence retains the original point-margin decision.
    const int net = gained - lost;
    return completed >= 64 && net >= 0.01 * completed && net > 2.5 * std::sqrt(gained + lost)
           ? other : winner;
}

// At the last decision before round 25 the only chance event left is
// four coloured dice and one white die. Exchanging a player's two fresh
// dice preserves every legal line, but doubles have half the weight.
struct LastRoll {
    std::array<int, 2> left, right;
    int white, weight;
};

std::vector<LastRoll> lastRolls(std::uint32_t seed) {
    std::vector<LastRoll> rolls;
    rolls.reserve(21 * 21 * 6);
    for (int a = 1; a <= 6; ++a) for (int b = a; b <= 6; ++b)
        for (int c = 1; c <= 6; ++c) for (int d = c; d <= 6; ++d)
            for (int w = 1; w <= 6; ++w)
                rolls.push_back({{a, b}, {c, d}, w, (1 + (a != b)) * (1 + (c != d))});
    // A timeout must not systematically favour low rolls.
    std::shuffle(rolls.begin(), rolls.end(), std::mt19937(seed));
    return rolls;
}

// Freeze each candidate's most visited continuation up to the next roll.
// Only the current player moves before that roll. Solve the subsequent
// *two* turns with both sets of dice public and normal tie breaks.
const Edge* reviewLastRoll(const State& root, const std::deque<InformationSet>& tree,
                           const Edge& winner, std::uint32_t seed, int remaining,
                           FinalRound::Clock::time_point deadline, RootTrialStats* stats) {
    constexpr int maxLines = 4;
    std::vector<const Edge*> ranked;
    for (const auto& e : tree.front().edges) if (e.visits) ranked.push_back(&e);
    std::stable_sort(ranked.begin(), ranked.end(), [](auto a, auto b) { return lessVisited(*b, *a); });
    std::array<PublicState, maxLines> lines;
    std::array<const Edge*, maxLines> choices{};
    int count = 0;
    for (const Edge* e : ranked) {
        lines[count] = root;
        if (!finishKnownRound(lines[count], e, tree)) {
            if (e == &winner) return nullptr;
            continue;
        }
        choices[count++] = e;
        if (count == maxLines) break;
    }
    if (count < 2) return nullptr;
    const auto rolls = lastRolls(seed);
    int completed = 0, weight = 0;
    std::array<int, maxLines> wins{}, noise{};
    for (const auto& roll : rolls) {
        if (remaining < count) break;
        std::array<bool, maxLines> won{};
        int i = 0;
        for (; i < count; ++i) {
            auto& s = lines[i];
            s.players[0].dice = roll.left;
            s.players[1].dice = roll.right;
            s.whiteDie = roll.white;
            auto& good = s.depotGoods[roll.white - 1][s.phaseGoods[4]];
            ++good;
            FinalRound solver{deadline, root.active};
            const auto result = solver.solve(s, -1, 1);
            --good;
            if (!result) break;
            won[i] = *result > 0;
        }
        if (i != count) break; // discard the whole interrupted comparison
        ++completed;
        remaining -= count;
        weight += roll.weight;
        for (int j = 0; j < count; ++j) {
            wins[j] += roll.weight * won[j];
            if (won[j] != won[0]) noise[j] += roll.weight * roll.weight;
        }
    }
    if (stats) {
        stats->lastRollCases = completed;
        stats->lastRollWeight = weight;
        for (int i = 0; i < count; ++i) {
            stats->lastRollChoices.push_back(choices[i]->legalIndex);
            stats->lastRollWins.push_back(wins[i]);
        }
        const int trials = completed * count;
        stats->simulations += trials;
        stats->simulatedPhaseEnds += trials;
        stats->nextRoundDepthCounts[0] += trials;
        stats->turnDepthCounts[0] += trials;
        stats->nextRoundTurnDepthCounts[0] += trials;
    }
    // With complete coverage even a one-outcome gain is real. Otherwise
    // require a clear paired advantage, counting a repeated permutation as
    // weight, never as multiple independent observations.
    int best = 0;
    for (int i = 1; i < count; ++i) {
        const int net = wins[i] - wins[0];
        if (wins[i] > wins[best] && (completed == static_cast<int>(rolls.size()) ||
            (completed >= 64 && net >= 0.01 * weight && net > 3 * std::sqrt(noise[i])))) best = i;
    }
    return choices[best];
}

struct RootPuct {
    const std::vector<double>& priors;
    double exploration;
    double total = 0;

    Edge& select(InformationSet& root) const {
        // Unvisited moves inherit the root mean, keeping Q in victory points
        // without a bias toward exploration when ahead or behind.
        const double firstPlay = root.visits ? total / root.visits : 0;
        const double scale = exploration * std::sqrt(std::max(1, root.visits));
        Edge* best = nullptr;
        double bestScore = -std::numeric_limits<double>::infinity();
        for (Edge& e : root.edges) {
            const double q = e.visits ? e.total / e.visits : firstPlay;
            const double score = q + scale * priors[e.legalIndex] / (1 + e.visits);
            if (score > bestScore) { bestScore = score; best = &e; }
        }
        return *best;
    }
};

int informationSetSearch(State root, const std::vector<Action>& legal, std::uint32_t seed,
                         MctsBudget budget, std::chrono::steady_clock::time_point start, bool learnedValue,
                         DuelSearch version,
                         std::vector<int>* visits = nullptr, const std::vector<int>& priority = {},
                         int trialsPerMove = 0, RootTrialStats* stats = nullptr, RootPuct* puct = nullptr) {
    const bool duel = version != DuelSearch::V1;
    const bool pure = version == DuelSearch::CatBoost && budget.pureMcts;
    const bool fullTurns = version == DuelSearch::V0_4 && budget.fullTurns;
    // Keep the current roll's complete action set. Below a new observation,
    // search both players' full turns without committing across a reveal.
    const bool futureTurns = version == DuelSearch::CatBoost && budget.futureTurns != FutureTurns::Off;
    const bool layered = futureTurns && layeredTurns(budget.futureTurns);
    const bool adaptive = futureTurns && budget.futureTurns == FutureTurns::Adaptive;
    if (layered) budget.tuning = {60, 80, 4, 6};
    const auto turnNode = [&](int rounds) { return fullTurns || (futureTurns && rounds > 0); };
    // Initiative may change on a new roll. Use position in the round, not player identity.
    const auto useTurnOverrides = [&](int rounds, int turnIndex) {
        return budget.turnScope == TurnScope::All ||
               (rounds == 1 && (turnIndex == 0 || budget.turnScope == TurnScope::NextRound));
    };
    const bool focused = version == DuelSearch::V0_8 || (!pure && usesPlanningValue(version)) ||
                         (version == DuelSearch::V0_4 && budget.deeperActions);
    if (focused && !budget.tuning.valid()) throw std::invalid_argument("invalid duel tuning");
    const double widthScale = focused ? budget.tuning.widthPercent / 100.0 : 1.0;
    const double innerUct = focused ? 5.0 * budget.tuning.explorationPercent / 100.0 : 5.0;
    const bool deepActions = focused || (version == DuelSearch::V0_4 && budget.deepActions);
    if ((fullTurns && deepActions) || (focused && budget.deepActions))
        throw std::invalid_argument("incompatible tree options");
    const bool finale = version == DuelSearch::CatBoost && root.phase == 5 && budget.finale != DuelFinale::Default;
    const auto horizon = finale ? DuelHorizon::PhaseEnd :
                         (version == DuelSearch::V0_4 || focused) ? budget.horizon : DuelHorizon::Default;
    // Include the round in progress. Even a phase-ending action must be
    // played before income or final scoring can enter the estimate.
    const int totalRounds = horizon == DuelHorizon::Six ? 6 :
                            horizon == DuelHorizon::PhaseEnd ? std::max(4, 6 - root.round) : 4;
    const int treeLimit = horizon == DuelHorizon::Default && !deepActions && !pure ? 2 : totalRounds;
    const bool reachesSettlement = (5 - root.phase) * 5 + 6 - root.round <= totalRounds;
    const bool checkLast = budget.checkLastTurn && version == DuelSearch::CatBoost && reachesSettlement;
    // From round 22 onward the short search already reaches settlement.
    const bool paired = version == DuelSearch::V0_5 && (root.phase < 5 || root.round == 1);
    const TurnPolicy rootPolicy = paired ? TurnPolicy::Routes : TurnPolicy::Basic;
    const TurnPolicy rolloutPolicy = version == DuelSearch::V0_6 ? TurnPolicy::Reserves : rootPolicy;
    if (budget.maxSimulations <= 0 || budget.time.count() <= 0) return 0;
    canonicalizeSupply(root);
    std::deque<InformationSet> tree(1); // stable addresses for the visited edges
    TurnPlanner planner;
    std::vector<Action> moves;
    const bool mergeTiles = !pure && version == DuelSearch::CatBoost && root.players.size() == 2;
    // Use a separate stream for the order of untried actions. No heuristic
    // shortlist, equivalent-action merging or beam search in pure UCT.
    std::optional<std::mt19937> untried;
    if (pure) untried.emplace(seed ^ 0x9e3779b9u);
    auto expandActions = [&](InformationSet& node, const State& state, const std::vector<Action>& actions) {
        if (!pure) return expand(node, state, actions, planner.scratch, mergeTiles);
        node.edges.reserve(actions.size());
        for (int i = 0; i < static_cast<int>(actions.size()); ++i)
            node.edges.emplace_back(actions[i], i);
        std::shuffle(node.edges.begin(), node.edges.end(), *untried);
    };
    if (fullTurns) expandTurns(tree.front(), root, legal, planner);
    else expandActions(tree.front(), root, legal);
    auto& rootEdges = tree.front().edges;
    if (puct) {
        rootEdges.erase(std::remove_if(rootEdges.begin(), rootEdges.end(), [&](const Edge& e) {
            return puct->priors[e.legalIndex] == 0;
        }), rootEdges.end());
        if (rootEdges.empty()) throw std::invalid_argument("missing represented PUCT move");
    }
    if (duel && !fullTurns && !pure) {
        int first = planner.plan(root, legal, 6, rootPolicy);
        if (mergeTiles) first = representativeMove(root, legal, first);
        const auto it = std::find_if(rootEdges.begin(), rootEdges.end(),
                                     [&](const Edge& e) { return e.legalIndex == first; });
        if (it != rootEdges.end()) std::rotate(rootEdges.begin(), it, it + 1);
    }
    auto next = rootEdges.begin();
    for (int index : priority) {
        auto it = std::find_if(next,rootEdges.end(),[&](const Edge& edge){return edge.legalIndex==index;});
        if (it!=rootEdges.end()) { std::rotate(next,it,it+1); ++next; }
    }
    int nominated = static_cast<int>(next - rootEdges.begin());
    if (paired) {
        // Give promising alternatives several common draws before UCT can
        // concentrate on a single good opening sample.
        nominated = std::min(12, static_cast<int>(rootEdges.size()));
        trialsPerMove = std::min(8, budget.maxSimulations / (4 * nominated));
    }
    if (stats) stats->candidates = nominated;
    if (!fullTurns && tree.front().edges.size() == 1) {
        int index = tree.front().edges.front().legalIndex;
        if (visits) (*visits)[index] = 1;
        return index;
    }
    if (puct && std::chrono::steady_clock::now() - start >= budget.time)
        return puct->select(tree.front()).legalIndex;
    std::mt19937 random(seed);
    std::vector<std::uint32_t> worldSeeds;
    const bool widen = version == DuelSearch::V0_7 || focused;
    // Widening can move the edges of an individual node. Give each chance
    // edge a stable pool index on demand instead of keying by its address.
    std::vector<RevealPool> pools;
    State s;
    std::vector<std::pair<double*, int>> path;
    std::vector<TurnPlan> rolloutPlans;

    // Both evaluation checkpoints use the same sampled continuation.
    auto simulate = [&](Edge* edge, std::uint32_t world) {
        InformationSet* node = &tree.front();
        s = root;
        if (!widen && (root.phase != 5 || root.round != 5)) shuffleWorld(s, world);
        path.clear();
        int completed = 0;
        std::optional<double> shortLead;
        int treeDepth = 0, nextRoundDepth = 0;
        int treeTurns = 0, nextRoundTurns = 0;
        unsigned compared = 0, thirdCompared = 0, fourthCompared = 0;
        bool opponentInTree = false, opponentTurn = false;
        Outcome* deferred = nullptr;
        for (int step = 0; step < 32 * treeLimit; ++step) {
            const int actor = s.active, phase = s.phase, round = s.round;
            const bool wholeTurn = turnNode(completed);
            const bool customTurn = wholeTurn && useTurnOverrides(completed, s.turnIndex);
            Action action;
            if (node) {
                if (step != 0 && pure) edge = &pureUct(*node);
                else if (step != 0) {
                    const double widening = focused && completed > 0 ? 0.25 : deepActions ? 0.5 : 1.5;
                    const int tier = adaptive && wholeTurn ? turnBeamTier(node->visits + 1) : 0;
                    if (tier && tier != turnBeamTier(node->visits)) {
                        // Widen once, before taking any pointers into this node
                        // for the current path. Only ancestor edges are live.
                        legalActions(s, moves);
                        expandTurns(*node, s, moves, planner, {}, budget.futureTurns);
                    }
                    // Cold nodes retain layered search's pace. After widening,
                    // try all new lines, then scale UCT by sqrt(4 / beam width)
                    // so extra exploration does not crowd out deeper replies.
                    const double uct = tier ? innerUct / std::sqrt(1 << tier) : innerUct;
                    // Change only the admission schedule of fixed-beam turns.
                    // Preserve UCT, current-round actions and chance sampling.
                    const auto pace = customTurn ? budget.turnPace : TurnPace::Default;
                    if (pace == TurnPace::All) {
                        // The full ranked beam is eligible on the first tree visit.
                        // A rollout stored beyond the beam retains its credit only.
                        const int limit = std::min(budget.turnBeam, static_cast<int>(node->edges.size()));
                        edge = &selectUct(*node, limit, uct * std::sqrt(std::log1p(node->visits)));
                    } else if (pace == TurnPace::Every32 || pace == TurnPace::Every64) {
                        const int interval = pace == TurnPace::Every32 ? 32 : 64;
                        const int limit = std::min(static_cast<int>(node->edges.size()), 2 + node->visits / interval);
                        edge = &selectUct(*node, limit, uct * std::sqrt(std::log1p(node->visits)));
                    } else {
                        const double rate = pace == TurnPace::Fast ? std::sqrt(1.0 / 8) : widening * widthScale;
                        edge = &selectEdge(*node, rate, uct, tier > 0);
                    }
                }
                action = edge->action;
                if (wholeTurn) {
                    // Reuse the regular transition for every action, including
                    // optional purchases and mandatory chains. Only the last
                    // action may change turns or reveal new information.
                    for (std::size_t i = 1; i < edge->turn.size(); ++i) {
                        apply(s, action);
                        if (s.finished || s.active != actor || s.phase != phase || s.round != round)
                            throw std::logic_error("turn plan crossed a turn boundary");
                        legalActions(s, moves);
                        action = moves.at(edge->turn[i]);
                    }
                }
                ++node->visits;
                ++edge->visits;
                path.emplace_back(&edge->total, actor);
                // A fresh reveal below can add a rollout to path for backup.
                // Only explicit tree decisions count towards search depth.
                if (stats) {
                    // Count a real comparison only when returning to an
                    // already sampled alternative after trying another one.
                    if (completed == 1 && node->tried >= 2 && edge->visits > 1)
                        compared |= 1u << actor;
                    if (completed == 2 && node->tried >= 2 && edge->visits > 1)
                        thirdCompared |= 1u << actor;
                    if (completed == 3 && node->tried >= 2 && edge->visits > 1)
                        fourthCompared |= 1u << actor;
                    if (edge->visits == 1) ++node->tried;
                    if (customTurn && budget.turnBeam > 4) edge->turnSelected = true;
                    const int length = wholeTurn ? static_cast<int>(edge->turn.size()) : 1;
                    treeDepth += length;
                    stats->branchingDecisions += node->edges.size() > 1;
                    opponentInTree |= actor != root.active;
                    if (phase != root.phase || round != root.round) {
                        if (!nextRoundDepth) {
                            if (node->edges.size() == 1) ++stats->nextRoundForced;
                            else if (edge->visits == 1) ++stats->nextRoundNewMoves;
                        }
                        nextRoundDepth += length;
                    }
                }
            } else {
                const Estate estate = inspect(s.players[s.active]);
                legalActions(s, moves, estate);
                int pick;
                if (duel && completed < 2 && freshTurn(s)) {
                    // Continue from the chosen full line. End now advances the
                    // original sampled world, including any new public reveal.
                    const bool record = wholeTurn && deferred;
                    pick = planner.plan(s, moves, 2, rolloutPolicy, &s, record ? &rolloutPlans : nullptr);
                    if (record) deferred->firstTurn = std::move(rolloutPlans.front().moves);
                    action = Action{Kind::End};
                } else {
                    pick = greedyAction(s, moves, version, planner.scratch, estate);
                    action = moves[pick];
                    if (wholeTurn && deferred) deferred->firstTurn.push_back(pick);
                }
                if (deferred && !wholeTurn) { deferred->firstMove = pick; deferred = nullptr; }
            }
            if ((widen && completed == 0) || (focused && node && completed + 1 < treeLimit)) {
                if (applyBeforeReveal(s, action)) {
                    // The first draw starts from canonical root supply. For a
                    // later market, remove any ordering left by earlier draws
                    // before reproducing this edge's public observation.
                    const std::uint32_t fresh = completed == 0 ? world : s.rng();
                    if (completed && s.round == 1) canonicalizeSupply(s);
                    std::optional<std::uint32_t> replay;
                    if (node && edge->visits > 1) {
                        if (edge->pool < 0) {
                            edge->pool = static_cast<int>(pools.size());
                            pools.emplace_back();
                        }
                        replay = pools[edge->pool].revisit(edge->visits - 1, fresh, focused ? &budget.tuning : nullptr,
                                                          layered && completed > 0);
                    }
                    shuffleWorld(s, replay.value_or(fresh));
                    revealRound(s);
                    if (replay) {
                        // Future rolls and remaining bags must not be locked
                        // to the observation we just repeated.
                        if (s.phase != 5 || s.round != 5) shuffleWorld(s, fresh);
                        if (stats) {
                            ++stats->reusedReveals;
                            stats->firstReplays += completed == 0;
                        }
                    }
                }
            } else {
                apply(s, action);
            }
            // Count round boundaries in duel search so changing initiative can't
            // leave an opponent's two dice unplayed on just one branch.
            const bool roundEnded = s.phase != phase || s.round != round;
            if ((deepActions || pure) && node && roundEnded && !s.finished) {
                // Fresh dice are interchangeable within a player's pair.
                // Canonicalize the simulation itself before indexing the
                // reveal so stored action indices always spend the right die.
                for (auto& player : s.players)
                    if (player.dice[0] > player.dice[1]) std::swap(player.dice[0], player.dice[1]);
            }
            const bool turnEnded = s.finished || roundEnded || s.active != actor;
            if (turnEnded) {
                deferred = nullptr;
                if (stats && node) {
                    ++treeTurns;
                    opponentTurn |= actor != root.active;
                    nextRoundTurns += phase != root.phase || round != root.round;
                }
            } else if (node && wholeTurn) {
                throw std::logic_error("incomplete turn plan");
            }
            const bool boundary = duel ? roundEnded : (actor == root.active && (s.active != actor || roundEnded));
            if (stats && node && phase == root.phase && (s.finished || s.phase != phase))
                ++stats->treePhaseEnds;
            if (s.finished) break;
            if (boundary && ++completed == treeLimit) break;

            // Expand one unseen action or public draw, then roll out from
            // there. A later identical draw can continue down this tree.
            if (pure && edge->visits == 1) break;
            if (!node || edge->visits == 1) {
                // Once outside the tree, use exactly the original greedy
                // continuation from round three, including partial turns.
                if (completed >= 2 && !deferred) break;
                node = nullptr;
                continue;
            }

            auto [it, fresh] = edge->outcomes.try_emplace(revealedAfter(s, phase, round));
            Outcome& outcome = it->second;
            if (pure && fresh && boundary) break;
            if (!pure && boundary && completed == 2 && !reachesSettlement) {
                // The path and this reveal fix the entire public position. The
                // projection only counts remaining supply, never its order.
                // Paths leaving the tree earlier are evaluated below as usual.
                if (fresh) outcome.shortLead = projectedLead(s, inspectDuel(s), version);
                else if (stats) ++stats->reusedProjections;
                shortLead = outcome.shortLead;
            }
            if (fresh && !it->first.empty()) {
                // Save the actual rollout choice. A combo can start with an
                // action other than the one-step heuristic's favorite.
                deferred = &outcome;
                path.emplace_back(&outcome.firstTotal, s.active);
                node = nullptr;
                continue;
            }
            if (!outcome.child) {
                outcome.child = tree.size();
                auto& child = tree.emplace_back();
                legalActions(s, moves);
                // completed now refers to the child, which may be the first turn after a roll.
                const bool turnChild = turnNode(completed);
                if (turnChild) {
                    const int beam = useTurnOverrides(completed, s.turnIndex) ? budget.turnBeam : 4;
                    expandTurns(child, s, moves, planner, outcome.firstTurn,
                                futureTurns ? budget.futureTurns : FutureTurns::Off, beam);
                    if (stats && beam > 4)
                        ++stats->wideTurnNodes[completed == 1 ? s.turnIndex : 2];
                } else expandActions(child, s, moves);
                if (!fresh && !pure) {
                    if (mergeTiles && !turnChild) outcome.firstMove = representativeMove(s, moves, outcome.firstMove);
                    const auto first = std::find_if(child.edges.begin(), child.edges.end(),
                        [&](const Edge& e) { return turnChild ? e.turn == outcome.firstTurn
                                                             : e.legalIndex == outcome.firstMove; });
                    if (first == child.edges.end()) throw std::logic_error("missing first rollout move");
                    child.visits = first->visits = 1;
                    child.tried = 1;
                    first->total = outcome.firstTotal;
                    outcome.firstTurn.clear();
                }
            }
            node = &tree[outcome.child];
            if (stats && boundary && completed == 2) ++stats->thirdRoundPaths;
            if (stats && boundary && completed == 3) ++stats->fourthRoundPaths;
            if (stats && boundary && completed == 4) ++stats->fifthRoundPaths;
            if (stats && boundary && completed == 5) ++stats->sixthRoundPaths;
        }
        std::array<double, 4> margins;
        const bool projected = version == DuelSearch::V0_4 || version == DuelSearch::V0_5 ||
                               version == DuelSearch::V0_6 || widen;
        if (pure && !s.finished) {
            auto estates = inspectDuel(s);
            playRounds(s, totalRounds - completed, version, planner.scratch, moves, estates);
            if (!s.finished) {
                const double lead = projectedLead(s, estates, version);
                margins = {lead, -lead, 0, 0};
            }
        } else if (projected && !s.finished) {
            // Neither checkpoint is used when the rollout reaches settlement.
            // Score all settled paths with the same ranking and tie breaks.
            auto estates = inspectDuel(s);
            if (!reachesSettlement && !shortLead) shortLead = projectedLead(s, estates, version);
            playRounds(s, totalRounds - completed, version, planner.scratch, moves, estates, checkLast, stats);
            if (!s.finished) {
                const double lead = (shortLead.value() + projectedLead(s, estates, version)) * 0.5;
                margins = {lead, -lead, 0, 0};
            }
        }
        if ((!projected && !pure) || s.finished) margins = leafMargins(s, learnedValue);
        if (version == DuelSearch::V3 && !s.finished) {
            const double lead = strategicLead(s, inspect(s.players[0]), inspect(s.players[1]));
            margins[0] += lead;
            margins[1] -= lead;
        }
        if (puct) puct->total += margins[root.active];
        for (auto [total, actor] : path) *total += margins[actor];
        if (stats) {
            stats->simulations = tree.front().visits;
            stats->treeActions += treeDepth;
            stats->maxTreeDepth = std::max(stats->maxTreeDepth, treeDepth);
            stats->opponentPaths += opponentInTree;
            stats->nextRoundPaths += nextRoundDepth > 0;
            stats->simulatedPhaseEnds += s.finished || s.phase != root.phase;
            stats->opponentTurnPaths += opponentTurn;
            stats->nextRoundCompared += nextRoundTurns >= 2 && compared == 3;
            stats->thirdRoundCompared += nextRoundTurns >= 4 && thirdCompared == 3;
            stats->fourthRoundCompared += nextRoundTurns >= 6 && fourthCompared == 3;
            auto countDepth = [](std::vector<int>& counts, int depth) {
                if (depth >= static_cast<int>(counts.size())) counts.resize(depth + 1);
                ++counts[depth];
            };
            countDepth(stats->nextRoundDepthCounts, nextRoundDepth);
            countDepth(stats->turnDepthCounts, treeTurns);
            countDepth(stats->nextRoundTurnDepthCounts, nextRoundTurns);
        }
        return margins[root.active];
    };

    using Clock = std::chrono::steady_clock;
    const auto deadline = start + budget.time;
    const bool review = finale && budget.finale == DuelFinale::WinReview && root.round < 5 &&
                        budget.maxSimulations >= 640;
    // With one die left for the second player in round 24, most top lines
    // can be frozen up to the last roll and then solved exactly in pairs.
    const auto& used = root.players[root.active].used;
    const bool penultimate = !pure && version == DuelSearch::CatBoost && !finale && root.phase == 5 &&
                             root.round == 4 && root.turnIndex == 1 && budget.maxSimulations >= 640;
    // A later purchase or bonus decision can reverse the win-rate gain
    // of the first choice. Continue reviewing until the roll actually occurs.
    const bool lastRoll = budget.lastRoll && penultimate && (used[0] || used[1]);
    const bool selective = !lastRoll && penultimate && root.effect == Effect::None && used[0] != used[1];
    const int reserve = lastRoll ? budget.maxSimulations / 4 :
                        selective ? std::min(256, budget.maxSimulations / 10) :
                        review ? budget.maxSimulations / 10 : 0;
    const int reviewDivisor = lastRoll || (review && root.round == 4) ? 2 : 5;
    const auto screenUntil = paired ? start + (deadline - start) * 2 / 3 :
                             reserve ? deadline - (deadline - start) / reviewDivisor : deadline;
    const int screenLimit = paired ? budget.maxSimulations - budget.maxSimulations / 3 :
                            budget.maxSimulations - 2 * reserve;
    auto& node = tree.front();
    auto searchUntil = [&](int limit, Clock::time_point until) {
        while (node.visits < limit && Clock::now() < until) {
            if (pure) {
                simulate(&pureUct(node), random());
                continue;
            }
            const bool trial = nominated > 0 && node.visits / nominated < trialsPerMove;
            Edge* edge;
            if (puct) edge = &puct->select(node);
            else if (trial) edge = &rootEdges[node.visits % nominated];
            else edge = &selectEdge(node);
            if (stats && trial) ++stats->trialVisits;
            // The n-th visit to each root move gets the same fresh draw.
            const auto sample = static_cast<std::size_t>(edge->visits);
            if (sample == worldSeeds.size()) worldSeeds.push_back(random());
            simulate(edge, worldSeeds[sample]);
        }
        return &*std::max_element(rootEdges.begin(), rootEdges.end(), lessVisited);
    };
    const Edge* winner = searchUntil(screenLimit, screenUntil);
    const Edge* reviewed = lastRoll && node.visits && Clock::now() < deadline
        ? reviewLastRoll(root, tree, *winner, seed ^ 0x9e3779b9u, budget.maxSimulations - node.visits,
                         deadline, stats) : nullptr;
    const Edge* other = reserve && !lastRoll ? runnerUp(rootEdges, *winner) : nullptr;
    if ((lastRoll && !reviewed) ||
        (selective && (!other || other->visits < 64 || std::abs(winner->total / winner->visits) > 8 ||
                       std::abs(winner->total / winner->visits - other->total / other->visits) > 1))) {
        // No close contest. Give all unused time and visits back to UCT.
        other = nullptr;
        winner = searchUntil(budget.maxSimulations, deadline);
    }
    if (stats) {
        stats->rootMoves = static_cast<int>(rootEdges.size());
        stats->rootVisited = node.tried;
        if (budget.turnBeam > 4) for (const auto& position : tree) {
            const auto& edges = position.edges;
            if (edges.size() <= 4 || edges.front().turn.empty()) continue;
            // The prior rollout may be appended outside the ranked beam.
            const int limit = std::min(budget.turnBeam, static_cast<int>(edges.size()));
            const auto end = edges.begin() + limit;
            const auto best = std::max_element(edges.begin(), edges.end(), lessVisited);
            for (int i = 0; i < 2; ++i) {
                const int from = 4 << i;
                if (from >= limit) break;
                const int tried = std::count_if(edges.begin() + from, end,
                                                [](const Edge& e){ return e.turnSelected; });
                stats->turnExtraNodes[i] += tried > 0;
                stats->turnExtraTried[i] += tried;
                stats->turnExtraLeaders[i] += best >= edges.begin() + from && best < end && best->turnSelected;
            }
        }
        if (adaptive) for (const auto& position : tree) {
            if (position.edges.empty() || position.edges.front().turn.empty()) continue;
            const int tier = turnBeamTier(position.visits);
            for (int i = 0; i <= tier; ++i) ++stats->turnBeamNodes[i];
            for (const auto& e : position.edges) {
                ++stats->turnBeamAdded[e.turnTier];
                stats->turnBeamTried[e.turnTier] += e.visits > 0;
            }
            if (tier) {
                const auto lead = std::max_element(position.edges.begin(), position.edges.end(), lessVisited);
                ++stats->turnBeamLeaders[lead->turnTier];
            }
        }
    }
    const int first = winner->legalIndex;
    if (stats && fullTurns) stats->turnPlan = winner->turn;
    if (stats) stats->shortChoice = first;
    if (pure) return first;
    if (visits) for (const auto& e : rootEdges) (*visits)[e.legalIndex] = e.visits;
    if (reviewed) return reviewed->legalIndex;
    if (other && other->visits && Clock::now() < deadline) {
        // Use the same independent sample prefix regardless of UCT speed.
        std::mt19937 fresh(seed ^ 0x9e3779b9u);
        winner = &reviewWins(root, tree, *winner, *other, selective ? fresh : random, reserve, deadline, stats);
    }
    if (version == DuelSearch::CatBoost)
        return skipWastedBuy(root, legal, *winner, tree, reachesSettlement && !other);
    if (!paired || node.visits >= budget.maxSimulations || Clock::now() >= deadline) return first;

    // Freeze the shortlist and its short-search estimates. Only compare
    // complete batches: every finalist faces exactly the same unseen draws.
    std::vector<Edge*> finalists;
    for (auto& e : rootEdges) if (e.visits) finalists.push_back(&e);
    if (finalists.size() < 2) return first;
    std::stable_sort(finalists.begin(), finalists.end(), [](auto a, auto b) { return lessVisited(*b, *a); });
    constexpr int maxFinalists = 4;
    const int count = std::min(maxFinalists, static_cast<int>(finalists.size()));
    if (stats) stats->finalists = count;
    std::array<double, maxFinalists> totals{}, batch{};
    // A small prior stabilizes the comparison when time allows few batches.
    for (int i = 0; i < count; ++i)
        totals[i] = 12 * finalists[i]->total / finalists[i]->visits;
    int best = first;
    while (budget.maxSimulations - node.visits >= count) {
        const auto world = random();
        for (int i = 0; i < count; ++i) {
            if (Clock::now() >= deadline) return best;
            batch[i] = simulate(finalists[i], world);
        }
        for (int i = 0; i < count; ++i) totals[i] += batch[i];
        const auto winner = std::max_element(totals.begin(), totals.begin() + count);
        best = finalists[winner - totals.begin()]->legalIndex;
        if (stats) ++stats->pairedWorlds;
    }
    return best;
}

// Nodes and chance pools stay at stable addresses until all four workers join.
// Only the owning worker appends to its arena. A parent lock protects edge
// statistics, reveal draws, and publication of each fully initialized child.
struct Arena {
    std::deque<ParallelNode> nodes;
    std::deque<RevealPool> chance;
    RootTrialStats data{};
    int collisions = 0;
    std::exception_ptr error;
};
struct TraceEdge {
    ParallelNode* node;
    Edge* edge;
    int seat;
};

Edge& selectShared(ParallelNode& n, double width, double uct) {
    const int limit = std::min(int(n.edges.size()), 2 + int(width * std::sqrt(n.visits)));
    const double bonus = uct * std::sqrt(std::log1p(n.visits));
    double bestScore = -std::numeric_limits<double>::infinity();
    Edge* best = &n.edges.front();
    for (int i = 0; i < limit; ++i) {
        Edge& e = n.edges[i];
        if (!e.visits) return e;
        // Count in-flight visits for exploration; impute the completed mean
        // minus five points for each pending rollout. No edits to e.total.
        const int done = e.visits - e.pending;
        const double score =
            done ? e.total / done - 5.0 * e.pending / e.visits + bonus / std::sqrt(e.visits) : -1e8 - e.pending;
        if (score > bestScore) {
            best = &e;
            bestScore = score;
        }
    }
    return *best;
}

int sharedSearch(State root, const std::vector<Action>& legal, std::uint32_t seed, MctsBudget budget,
                 std::chrono::steady_clock::time_point start, RootTrialStats* output) {
    constexpr int workers = 4;
    using Clock = std::chrono::steady_clock;
    const auto deadline = start + budget.time;
    constexpr auto version = DuelSearch::CatBoost;
    constexpr int treeLimit = 4;
    const bool reachesSettlement = (5 - root.phase) * 5 + 6 - root.round <= treeLimit;
    canonicalizeSupply(root);
    ParallelNode head;
    TurnPlanner init;
    expand(head, root, legal, init.scratch, true);
    const int first = representativeMove(root, legal, init.plan(root, legal, 6, TurnPolicy::Basic));
    auto it =
        std::find_if(head.edges.begin(), head.edges.end(), [&](const Edge& e) { return e.legalIndex == first; });
    if (it != head.edges.end()) std::rotate(head.edges.begin(), it, it + 1);
    if (head.edges.size() == 1) return head.edges.front().legalIndex;
    std::mt19937 random(seed);
    std::vector<std::uint32_t> worlds;
    worlds.reserve(8192);
    std::array<Arena, workers> arenas;
    std::atomic<bool> failed{false};
    auto run = [&](int tid) {
        Arena& arena = arenas[tid];
        try {
            State s;
            TurnPlanner planner;
            std::vector<Action> moves;
            std::vector<TraceEdge> path;
            path.reserve(32);
            RootTrialStats* stats = &arena.data;
            while (!failed.load(std::memory_order_relaxed) && Clock::now() < deadline) {
                ParallelNode* node = &head;
                s = root;
                path.clear();
                int completed = 0;
                std::optional<double> shortLead;
                std::uint32_t world = 0;
                int treeDepth = 0, nextRoundDepth = 0, treeTurns = 0, nextRoundTurns = 0;
                unsigned compared = 0, thirdCompared = 0, fourthCompared = 0;
                bool opponentInTree = false, opponentTurn = false;
                Outcome* deferred = nullptr;
                ParallelNode* owner = nullptr;
                int deferredSeat = -1;
                for (int step = 0; step < 32 * treeLimit; ++step) {
                    const int actor = s.active, phase = s.phase, round = s.round;
                    Action action;
                    Edge* edge = nullptr;
                    int ticket = 0;
                    bool draw = false;
                    std::optional<std::uint32_t> replay;
                    std::uint32_t fresh = 0;
                    if (node) {
                        std::lock_guard<ParallelNode> lock(*node);
                        if (!step && (node->visits >= budget.maxSimulations || Clock::now() >= deadline)) return;
                        edge = &selectShared(*node, !step ? 1.5 : (completed ? 0.25 : 0.5), 5.0);
                        if (!step) {
                            const auto index = std::size_t(edge->visits);
                            if (index == worlds.size()) worlds.push_back(random());
                            world = worlds[index];
                        }
                        action = edge->action;
                        ++node->visits;
                        ticket = ++edge->visits;
                        ++edge->pending;
                        path.push_back({node, edge, actor});
                        // A comparison requires an observed result, not a pending visit.
                        if (node->tried >= 2 && edge->visits > edge->pending) {
                            if (completed == 1) compared |= 1u << actor;
                            if (completed == 2) thirdCompared |= 1u << actor;
                            if (completed == 3) fourthCompared |= 1u << actor;
                        }
                        ++treeDepth;
                        stats->branchingDecisions += node->edges.size() > 1;
                        opponentInTree |= actor != root.active;
                        if (phase != root.phase || round != root.round) {
                            if (!nextRoundDepth) {
                                if (node->edges.size() == 1)
                                    ++stats->nextRoundForced;
                                else if (ticket == 1)
                                    ++stats->nextRoundNewMoves;
                            }
                            ++nextRoundDepth;
                        }
                        if (completed + 1 < treeLimit) {
                            draw = applyBeforeReveal(s, action);
                            if (draw) {
                                fresh = completed == 0 ? world : s.rng();
                                if (ticket > 1) {
                                    if (!edge->sharedPool) edge->sharedPool = &arena.chance.emplace_back();
                                    replay = edge->sharedPool->revisit(ticket - 1, fresh, &budget.tuning, false);
                                }
                            }
                        } else
                            apply(s, action);
                    } else {
                        const auto estate = inspect(s.players[s.active]);
                        legalActions(s, moves, estate);
                        int pick;
                        if (completed < 2 && freshTurn(s)) {
                            pick = planner.plan(s, moves, 2, TurnPolicy::Basic, &s);
                            action = Action{Kind::End};
                        } else {
                            pick = greedyAction(s, moves, version, planner.scratch, estate);
                            action = moves[pick];
                        }
                        if (deferred && deferred->firstMove < 0) deferred->firstMove = pick;
                        if (completed == 0) {
                            draw = applyBeforeReveal(s, action);
                            fresh = world;
                        } else
                            apply(s, action);
                    }
                    if (draw) {
                        if (completed && s.round == 1) canonicalizeSupply(s);
                        shuffleWorld(s, replay.value_or(fresh));
                        revealRound(s);
                        if (replay) {
                            if (s.phase != 5 || s.round != 5) shuffleWorld(s, fresh);
                            ++stats->reusedReveals;
                            stats->firstReplays += completed == 0;
                        }
                    }
                    const bool boundary = s.phase != phase || s.round != round;
                    if (node && boundary && !s.finished)
                        for (auto& p : s.players)
                            if (p.dice[0] > p.dice[1]) std::swap(p.dice[0], p.dice[1]);
                    if (node && (s.finished || boundary || s.active != actor)) {
                        ++treeTurns;
                        opponentTurn |= actor != root.active;
                        nextRoundTurns += phase != root.phase || round != root.round;
                    }
                    if (node && phase == root.phase && (s.finished || s.phase != phase)) ++stats->treePhaseEnds;
                    if (s.finished) break;
                    if (boundary && ++completed == treeLimit) break;
                    if (!node || ticket == 1) {
                        if (completed >= 2) break;
                        node = nullptr;
                        continue;
                    }
                    auto key = revealedAfter(s, phase, round);
                    const bool hasReveal = !key.empty();
                    const bool checkpoint = boundary && completed == 2 && !reachesSettlement;
                    ParallelNode* child = nullptr;
                    Outcome* outcome = nullptr;
                    bool novel = false;
                    {
                        std::lock_guard<ParallelNode> lock(*node);
                        auto entry = edge->outcomes.try_emplace(std::move(key));
                        novel = entry.second;
                        auto& record = entry.first->second;
                        if (!record.building) {
                            outcome = &record;
                            child = record.sharedChild;
                            if (!child) record.building = true;
                            if (checkpoint && !novel) {
                                shortLead = record.shortLead;
                                ++stats->reusedProjections;
                            }
                        }
                    }
                    // A different worker is building this outcome. Do a rollout
                    // without touching its pending first choice or partial estimate.
                    if (!outcome) {
                        ++arena.collisions;
                        if (completed >= 2) break;
                        node = nullptr;
                        continue;
                    }
                    if (novel && checkpoint)
                        shortLead = outcome->shortLead = projectedLead(s, inspectDuel(s), version);
                    if (novel && hasReveal) {
                        owner = node;
                        deferred = outcome;
                        deferredSeat = s.active;
                        node = nullptr;
                        continue;
                    }
                    if (!child) {
                        child = &arena.nodes.emplace_back();
                        legalActions(s, moves);
                        expand(*child, s, moves, planner.scratch, true);
                        if (!novel) {
                            const int k = representativeMove(s, moves, outcome->firstMove);
                            auto prior = std::find_if(child->edges.begin(), child->edges.end(),
                                                      [&](const Edge& e) { return e.legalIndex == k; });
                            if (prior == child->edges.end()) throw std::logic_error("shared first move");
                            child->visits = prior->visits = child->tried = 1;
                            prior->total = outcome->firstTotal;
                        }
                        std::lock_guard<ParallelNode> lock(*node);
                        outcome->sharedChild = child;
                        outcome->building = false;
                    }
                    node = child;
                    if (boundary && completed == 2) ++stats->thirdRoundPaths;
                    if (boundary && completed == 3) ++stats->fourthRoundPaths;
                }
                std::array<double, 4> margins{};
                if (!s.finished) {
                    auto estates = inspectDuel(s);
                    if (!reachesSettlement && !shortLead) shortLead = projectedLead(s, estates, version);
                    playRounds(s, treeLimit - completed, version, planner.scratch, moves, estates, false, stats);
                    if (!s.finished) {
                        const double lead = (shortLead.value() + projectedLead(s, estates, version)) * 0.5;
                        margins = {lead, -lead, 0, 0};
                    }
                }
                if (s.finished) margins = leafMargins(s, false);
                if (deferred) {
                    std::lock_guard<ParallelNode> lock(*owner);
                    if (deferred->firstMove < 0) throw std::logic_error("missing rollout");
                    deferred->firstTotal = margins[deferredSeat];
                    deferred->building = false;
                }
                for (auto it = path.rbegin(); it != path.rend(); ++it) {
                    std::lock_guard<ParallelNode> lock(*it->node);
                    Edge* e = it->edge;
                    if (e->pending == e->visits) ++it->node->tried;
                    --e->pending;
                    e->total += margins[it->seat];
                }
                ++stats->simulations;
                stats->treeActions += treeDepth;
                stats->maxTreeDepth = std::max(stats->maxTreeDepth, treeDepth);
                stats->opponentPaths += opponentInTree;
                stats->nextRoundPaths += nextRoundDepth > 0;
                stats->simulatedPhaseEnds += s.finished || s.phase != root.phase;
                stats->opponentTurnPaths += opponentTurn;
                stats->nextRoundCompared += nextRoundTurns >= 2 && compared == 3;
                stats->thirdRoundCompared += nextRoundTurns >= 4 && thirdCompared == 3;
                stats->fourthRoundCompared += nextRoundTurns >= 6 && fourthCompared == 3;
                auto countDepth = [](std::vector<int>& counts, int depth) {
                    if (depth >= static_cast<int>(counts.size())) counts.resize(depth + 1);
                    ++counts[depth];
                };
                countDepth(stats->nextRoundDepthCounts, nextRoundDepth);
                countDepth(stats->turnDepthCounts, treeTurns);
                countDepth(stats->nextRoundTurnDepthCounts, nextRoundTurns);
            }
        } catch (...) {
            arena.error = std::current_exception();
            failed.store(true);
        }
    };
    std::thread threads[workers - 1];
    try {
        for (int i = 1; i < workers; ++i)
            threads[i - 1] = std::thread(run, i);
    } catch (...) {
        failed.store(true);
        for (auto& t : threads)
            if (t.joinable()) t.join();
        throw;
    }
    run(0);
    for (auto& t : threads)
        if (t.joinable()) t.join();
    RootTrialStats all{};
    auto add = [](auto& a, const auto& b) {
        if (a.size() < b.size()) a.resize(b.size());
        for (size_t j = 0; j < b.size(); ++j)
            a[j] += b[j];
    };
    for (int i = 0; i < workers; i++) {
        const auto& arena = arenas[i];
        if (arena.error) std::rethrow_exception(arena.error);
        const auto& q = arena.data;
        all.perWorker.push_back(q.simulations);
        all.collisions += arena.collisions;
        all.maxTreeDepth = std::max(all.maxTreeDepth, q.maxTreeDepth);
        all.simulations += q.simulations;
        all.treeActions += q.treeActions;
        all.branchingDecisions += q.branchingDecisions;
        all.opponentPaths += q.opponentPaths;
        all.nextRoundPaths += q.nextRoundPaths;
        all.reusedReveals += q.reusedReveals;
        all.reusedProjections += q.reusedProjections;
        all.firstReplays += q.firstReplays;
        all.nextRoundCompared += q.nextRoundCompared;
        all.nextRoundForced += q.nextRoundForced;
        all.nextRoundNewMoves += q.nextRoundNewMoves;
        all.thirdRoundPaths += q.thirdRoundPaths;
        all.thirdRoundCompared += q.thirdRoundCompared;
        all.fourthRoundPaths += q.fourthRoundPaths;
        all.fourthRoundCompared += q.fourthRoundCompared;
        all.fifthRoundPaths += q.fifthRoundPaths;
        all.sixthRoundPaths += q.sixthRoundPaths;
        all.treePhaseEnds += q.treePhaseEnds;
        all.simulatedPhaseEnds += q.simulatedPhaseEnds;
        all.lastTurnChecks += q.lastTurnChecks;
        all.lastTurnImprovements += q.lastTurnImprovements;
        all.opponentTurnPaths += q.opponentTurnPaths;
        all.trialVisits += q.trialVisits;
        add(all.turnDepthCounts, q.turnDepthCounts);
        add(all.nextRoundTurnDepthCounts, q.nextRoundTurnDepthCounts);
        add(all.nextRoundDepthCounts, q.nextRoundDepthCounts);
    }
    auto validate = [](const ParallelNode& node) {
        int visits = 0, tried = 0;
        for (const auto& e : node.edges) {
            if (e.pending || !std::isfinite(e.total)) throw std::logic_error("bad edge");
            visits += e.visits;
            tried += e.visits > 0;
#ifdef AUDIT_SHARED
            for (const auto& o : e.outcomes)
                if (o.second.building) throw std::logic_error("unfinished outcome");
#endif
        }
        if (node.visits != visits || node.tried != tried) throw std::logic_error("unbalanced node");
    };
    validate(head);
#ifdef AUDIT_SHARED
    for (const auto& a : arenas)
        for (const auto& node : a.nodes)
            validate(node);
#endif
    if (head.visits != all.simulations) throw std::logic_error("lost simulations");
    all.rootMoves = head.edges.size();
    all.rootVisited = head.tried;
    const auto& best = *std::max_element(head.edges.begin(), head.edges.end(), lessVisited);
    all.shortChoice = best.legalIndex;
    if (output) *output = std::move(all);
    const std::deque<InformationSet> empty;
    return skipWastedBuy(root, legal, best, empty, reachesSettlement);
}

} // namespace

double planningMargin(const State& s) {
    if (s.players.size() != 2) throw std::invalid_argument("expected two players");
    if (s.finished) return s.players[0].score - s.players[1].score;
    if (s.turnIndex != 0 || !freshTurn(s)) throw std::invalid_argument("expected a fresh round");
    return scoreProjection(s, inspectDuel(s), DuelSearch::V0_9);
}

double catBoostMargin(State s) {
    if (s.players.size() != 2) throw std::invalid_argument("expected two players");
    if (s.finished) return s.players[0].score - s.players[1].score;
    if (s.turnIndex != 0 || !freshTurn(s)) throw std::invalid_argument("expected a fresh round");
    return projectedLead(s, inspectDuel(s), DuelSearch::CatBoost);
}

State publicSearchWorld(const State& state, unsigned sample) {
    return sampledWorld(state, publicSeed(state) ^ (0x9e3779b9u * (sample+1)));
}

int heuristicFirstAction(const State& state, const std::vector<Action>& legal, DuelSearch version) {
    if (legal.size() == 1) return 0;
    PublicState scratch;
    return greedyAction(state, legal, version, scratch, inspect(state.players[state.active]), false);
}

std::vector<int> heuristicActionOrder(const State& state, const std::vector<Action>& legal) {
    std::vector<int> order;
    PublicState scratch;
    for (const auto& candidate : choices(state, legal, scratch)) order.push_back(candidate.index);
    return order;
}

int guidedRootSearch(const State& state, MctsBudget budget, std::chrono::steady_clock::time_point started,
                     const std::vector<int>& priority, int trialsPerMove, RootTrialStats* stats) {
    if (priority.empty()) throw std::invalid_argument("empty root priority");
    if (stats) *stats = {};
    if (budget.maxSimulations <= 0 || std::chrono::steady_clock::now()-started>=budget.time) return priority.front();
    return informationSetSearch(state, legalActions(state), publicSeed(state), budget, started, false,
                                DuelSearch::V1, nullptr, priority, trialsPerMove, stats);
}

int rootPuctSearch(const State& state, MctsBudget budget, std::chrono::steady_clock::time_point start,
                   const std::vector<double>& priors, double exploration, std::vector<int>& visits) {
    const auto legal = legalActions(state);
    visits.assign(legal.size(), 0);
    if (legal.empty()) return -1;
    if (priors.size() != legal.size() || !std::isfinite(exploration) || exploration <= 0 ||
        std::any_of(priors.begin(), priors.end(), [](double p){ return !std::isfinite(p) || p < 0; }) ||
        std::abs(std::accumulate(priors.begin(), priors.end(), 0.0) - 1) > 1e-6)
        throw std::invalid_argument("invalid root PUCT distribution or exploration constant");
    if (budget.maxSimulations <= 0 || std::chrono::steady_clock::now() - start >= budget.time)
        return static_cast<int>(std::max_element(priors.begin(),priors.end()) - priors.begin());
    RootPuct puct{priors, exploration};
    return informationSetSearch(state, legal, publicSeed(state), budget, start, false,
                                DuelSearch::V1, &visits, {}, 0, nullptr, &puct);
}

int teacherAction(const State& state, MctsBudget budget, std::vector<int>& visits) {
    const auto start = std::chrono::steady_clock::now();
    const auto moves = legalActions(state);
    visits.assign(moves.size(), 0);
    if (moves.empty()) return -1;
    if (moves.size() == 1) { visits[0] = 1; return 0; }
    return informationSetSearch(state, moves, publicSeed(state), budget, start, false, DuelSearch::V1, &visits);
}

double heuristicPlayerValue(const State& state, int seat) {
    return value(state, seat);
}

int choose_action(const State& state, int difficulty, MctsBudget budget, DuelSearch version, RootTrialStats* stats) {
    const auto start = std::chrono::steady_clock::now();
    if (stats) *stats = {};
    if (budget.sharedTree &&
        (version != DuelSearch::CatBoost || difficulty != 2 || state.players.size() != 2 ||
         budget.futureTurns != FutureTurns::Off || budget.lastRoll || budget.checkLastTurn ||
         budget.finale != DuelFinale::Default || budget.horizon != DuelHorizon::Default ||
         budget.fullTurns || budget.deepActions || budget.deeperActions || budget.pureMcts))
        throw std::invalid_argument("共享树只支持双人高级档 CatBoost，不能混用其他搜索实验。");
    if (budget.turnScope != TurnScope::All && budget.turnBeam == 4)
        throw std::invalid_argument("限定整回合加宽范围需要束宽 8 或 16。");
    if ((budget.turnBeam != 4 || budget.turnPace != TurnPace::Default) &&
        (budget.futureTurns != FutureTurns::Layered || version != DuelSearch::CatBoost ||
         state.players.size() != 2 || difficulty != 2 ||
         (budget.turnBeam != 4 && budget.turnBeam != 8 && budget.turnBeam != 16)))
        throw std::invalid_argument("整回合束宽和逐条开放只支持双人高级档分层搜索，束宽可选 4、8 或 16。");
    if (budget.pureMcts && (version != DuelSearch::CatBoost || difficulty != 2 || state.players.size() != 2 ||
                            budget.futureTurns != FutureTurns::Off || budget.lastRoll || budget.checkLastTurn ||
                            budget.finale != DuelFinale::Default || budget.horizon != DuelHorizon::Default ||
                            budget.fullTurns || budget.deepActions || budget.deeperActions))
        throw std::invalid_argument("纯 MCTS 只支持双人高级档 CatBoost，不能混用其他搜索实验。");
    if (difficulty >= 3 && state.players.size() != 2)
        throw std::invalid_argument("价值模型只支持双人局。");
    const auto legal = legalActions(state);
    if (legal.empty()) return -1;
    if (legal.size() == 1) return 0;

    const bool lastRound = state.phase == 5 && state.round == 5;
    if (difficulty == 1 && state.players.size() == 2 && lastRound && state.turnIndex == 1) {
        // No opponent or random draw remains. Compare complete scoring lines
        // before applying the intermediate policy's five-move cutoff.
        FinalRound solver{start + std::min(budget.time, std::chrono::milliseconds(30)), state.active};
        const int pick = solver.bestMove(state);
        if (pick >= 0) return pick;
    }
    const auto seed = publicSeed(state);
    if (difficulty == 2 || difficulty == 4) {
        if (difficulty == 4 || state.players.size() != 2) version = DuelSearch::V1;
        if (budget.maxSimulations <= 0 || budget.time.count() <= 0) return 0;
        if (version != DuelSearch::V1 && lastRound && !budget.pureMcts) {
            // Leave time for a normal search if a large endgame cannot be proven.
            FinalRound solver{start + budget.time * 4 / 5, state.active};
            const int pick = solver.bestMove(state);
            if (pick >= 0) return pick;
        }
        // Preserve the existing last-die review in round 24 and exact endgame fallback.
        const auto& used = state.players[state.active].used;
        const bool reviewStep = state.phase == 5 && state.round == 4 && state.turnIndex == 1 &&
            state.effect == Effect::None && used[0] != used[1] && budget.maxSimulations >= 640;
        if (budget.sharedTree && !lastRound && !reviewStep && budget.maxSimulations >= 4)
            return sharedSearch(state, legal, seed, budget, start, stats);
        return informationSetSearch(state, legal, seed, budget, start, difficulty == 4, version,
                                    nullptr, {}, 0, stats);
    }
    const State world = sampledWorld(state, seed);
    PublicState scratch;
    const auto ordered = choices(world, legal, scratch);
    if (difficulty <= 0) {
        // Casual still builds toward objectives, with noise between nearby moves.
        std::mt19937 rng(seed);
        std::uniform_real_distribution<double> noise(0, 6.0);
        Candidate best{-1, -std::numeric_limits<double>::infinity()};
        for (auto c : ordered) {
            c.score += noise(rng);
            if (c.score > best.score) best = c;
        }
        return best.index;
    }

    std::vector<Candidate> shortlist;
    for (auto c : ordered) {
        if (std::any_of(shortlist.begin(), shortlist.end(), [&](Candidate seen) {
            return interchangeable(legal[c.index], legal[seen.index], state);
        })) continue;
        shortlist.push_back({c.index, 0});
        if (shortlist.size() == 5) break;
    }
    for (auto& c : shortlist) c.score = simulateTurn(world, legal[c.index], difficulty == 3);
    return std::max_element(shortlist.begin(), shortlist.end(), [](const Candidate& a, const Candidate& b) {
        return a.score < b.score;
    })->index;
}

} // namespace burgundy
