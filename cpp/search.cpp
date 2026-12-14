#include "search.hpp"
#include "game.hpp"
#include "value_model.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <deque>
#include <limits>
#include <map>
#include <numeric>
#include <optional>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace burgundy {
namespace {

constexpr double dieValue = 3.4;

struct Estate {
    std::array<bool, 37> open{};
    std::array<int, 37> regionFill{};
    std::array<int, 37> cityBuildings{};
    std::array<int, 6> colorCount{};
    std::array<int, 9> buildings{};
    int species = 0;
};

Estate inspect(const Player& p) {
    Estate e;
    const auto& adjacent = neighbors();
    const auto& groups = regions(p.map);
    for (int i = 0; i < 37; ++i) {
        if (!p.estate[i]) continue;
        const Tile& t = *p.estate[i];
        ++e.colorCount[static_cast<int>(t.color)];
        for (int n : adjacent[i]) e.open[n] = true;
        for (int n : groups[i]) {
            ++e.regionFill[n];
            if (t.color == Color::Building) e.cityBuildings[n] |= 1 << t.kind;
        }
        if (t.color == Color::Building) ++e.buildings[t.kind];
        if (t.color == Color::Pasture) e.species |= 1 << t.kind;
    }
    return e;
}

int bitCount(int mask) {
    int count = 0;
    for (; mask; mask &= mask - 1) ++count;
    return count;
}

double regionValue(int filled, int size, int phase) {
    const int reward = size * (size + 1) / 2 + 2 * (6 - phase);
    if (filled == size) return reward;
    const double fraction = static_cast<double>(filled) / size;
    return 0.65 * reward * fraction * fraction;
}

int remainingDice(const State& s, int id) {
    if (id == s.active) {
        const auto& used = s.players[id].used;
        return !used[0] + !used[1];
    }
    const auto first = s.order.begin() + s.turnIndex + 1;
    return std::find(first, s.order.end(), id) != s.order.end() ? 2 : 0;
}

double knowledgeValue(const Player& p, const Estate& e, int id, double horizon) {
    if (id >= 16 && id <= 23) return 4 * e.buildings[scoringBuilding(id)] + 1.2 * horizon;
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

double tileBenefit(const State& s, const Player& p, const Estate& e, const Tile& t, double horizon) {
    switch (t.color) {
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
};

void destinations(const State& s, const Player& p, const Estate& e, const Tile& t, double horizon,
                  Destinations& options) {
    options.entries[options.size++] = {-1, 0.65 * horizon};
    const double benefit = tileBenefit(s, p, e, t, horizon);
    const auto& cells = board(p.map);
    const auto& groups = regions(p.map);
    for (int i = 0; i < 37; ++i) {
        if (!e.open[i] || p.estate[i] || cells[i].color != t.color) continue;
        if (t.color == Color::Building && !p.knowledge[1] && (e.cityBuildings[i] & (1 << t.kind))) continue;
        const int size = static_cast<int>(groups[i].size());
        const int filled = e.regionFill[i];
        const double gain = regionValue(filled + 1, size, s.phase) - regionValue(filled, size, s.phase);
        double animals = 0;
        if (t.color == Color::Pasture) {
            for (int n : groups[i]) {
                if (p.estate[n] && p.estate[n]->kind == t.kind)
                    animals += p.estate[n]->count + (p.knowledge[7] ? 1 : 0);
            }
        }
        options.entries[options.size++] = {i, 0.8 + 0.47 * (gain + benefit + animals)};
    }
}

double stockValue(const State& s, const Player& p, const Estate& e, int diceLeft, double horizon) {
    if (p.storage.empty()) return 0;
    std::array<Destinations, 3> options;
    for (std::size_t j = 0; j < p.storage.size(); ++j)
        destinations(s, p, e, p.storage[j], horizon, options[j]);
    if (p.storage.size() == 1) {
        return std::max_element(options[0].begin(), options[0].end(), [](Destination a, Destination b) {
            return a.value < b.value;
        })->value;
    }
    auto conflict = [&](Destination a, Destination b, int first, int second) {
        if (a.cell < 0 || b.cell < 0) return false;
        if (a.cell == b.cell) return true;
        const Tile& t = p.storage[first];
        return !p.knowledge[1] && t.color == Color::Building && p.storage[second].color == Color::Building &&
               t.kind == p.storage[second].kind && regions(p.map)[a.cell].front() == regions(p.map)[b.cell].front();
    };
    double best = 0;
    for (const auto& a : options[0]) {
        for (const auto& b : options[1]) {
            if (conflict(a, b, 0, 1)) continue;
            if (p.storage.size() == 2) {
                const double second = diceLeft >= 2 ? std::min(a.value, b.value) : 0;
                best = std::max(best, std::max(a.value, b.value) + 0.70 * second);
                continue;
            }
            for (const auto& c : options[2]) {
                if (conflict(c, a, 2, 0) || conflict(c, b, 2, 1)) continue;
                std::array<double, 3> values{a.value, b.value, c.value};
                std::sort(values.begin(), values.end(), std::greater<double>());
                const double worth = values[0] + (diceLeft >= 2 ? 0.70 * values[1] : 0)
                                               + (diceLeft >= 3 ? 0.45 * values[2] : 0);
                best = std::max(best, worth);
            }
        }
    }
    return best;
}

double effectValue(Effect effect) {
    switch (effect) {
    case Effect::None: return 0;
    case Effect::Castle: return 5.2;
    case Effect::CityHall: return 4.6;
    case Effect::Ship:
    case Effect::Warehouse: return 2.5;
    default: return 3.0;
    }
}

// Remaining dice put a free purchase, a mandatory bonus choice and a die action
// on the same scale. This also keeps comparisons consistent across round changes.
double estateValue(const State& s, int id, const Estate& e) {
    const Player& p = s.players[id];
    const int roundsLeft = 5 * (5 - s.phase) + 5 - s.round;
    const int diceLeft = roundsLeft * 2 + remainingDice(s, id);
    const double horizon = (diceLeft + 1) / 51.0;
    double v = p.score + endPoints(p).total() + diceLeft * dieValue;
    v += std::min(p.workers, 3) * (0.9 * std::min(1.0, diceLeft / 3.0));
    v += std::min(p.silver, 4) * (0.55 * std::min(1.0, diceLeft / 3.0));
    v += e.colorCount[static_cast<int>(Color::Mine)] * (6 - s.phase) * (p.knowledge[2] ? 2.1 : 1.35);
    for (int k = 1; k <= 14; ++k)
        if (p.knowledge[k]) v += knowledgeValue(p, e, k, horizon);
    const auto& groups = regions(p.map);
    for (int i = 0; i < 37; ++i) {
        const auto& region = groups[i];
        const int size = static_cast<int>(region.size());
        // regions() starts each component at the lowest numbered cell.
        if (i == region.front() && e.regionFill[i] && e.regionFill[i] != size)
            v += regionValue(e.regionFill[i], size, s.phase) * std::min(1.0, diceLeft / 4.0);
        if (e.open[i] && !p.estate[i]) v += 0.20 * horizon;
    }
    for (int n : p.goods)
        v += (n == 0 ? 0.0 : ((n - 1) * 0.75 + 0.25) * (s.players.size() - 1) * std::min(1.0, diceLeft / 3.0));
    v += p.ships * 0.45 * horizon;
    if (s.active == id) v += effectValue(s.effect);
    const bool canBuild = diceLeft > 0 || (id == s.active && (s.effect == Effect::Castle || s.effect == Effect::CityHall));
    if (canBuild) v += stockValue(s, p, e, diceLeft, horizon);
    const int built = std::accumulate(e.colorCount.begin(), e.colorCount.end(), 0);
    v += 1.25 * built * std::min(1.0, diceLeft / 8.0);
    return v;
}

double value(const State& s, int id) {
    if (!s.finished) return estateValue(s, id, inspect(s.players[id]));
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
// zero this round plus two next round becomes two this round. estateValue
// needs neither the new dice faces nor the market, so stop before rolling.
template<class Emit>
void scoreActions(const State& s, const std::vector<Action>& actions, Emit emit) {
    const Player& actor = s.players[s.active];
    if (s.round == 5 && s.turnIndex + 1 == static_cast<int>(s.players.size()) &&
        (actor.used[0] || actor.used[1])) {
        // Phase income and final scoring require the full transition. Keep
        // any replenishment independent of the rollout's hidden supply.
        const State world = s.phase == 5 ? s : sampledWorld(s, publicSeed(s));
        State next;
        for (int i = 0; i < static_cast<int>(actions.size()); ++i) {
            next = world;
            apply(next, actions[i]);
            emit(i, value(next, s.active));
        }
        return;
    }

    State next = s;
    const Estate estate = inspect(actor);
    for (int i = 0; i < static_cast<int>(actions.size()); ++i) {
        const Action& a = actions[i];
        applyActionEffects(next, a);
        emit(i, a.kind == Kind::Place ? value(next, s.active) : estateValue(next, s.active, estate));

        // Restore the fields touched by applyActionEffects. Reuse the storage
        // and depot allocations without copying other players, supply or RNG.
        next.players[s.active] = actor;
        next.effect = s.effect;
        next.bought = s.bought;
        if (a.kind == Kind::Take || a.kind == Kind::Buy) next.depots[a.depot] = s.depots[a.depot];
        if (a.kind == Kind::Collect) next.depotGoods = s.depotGoods;
        if (a.kind == Kind::Place) {
            next.bonusClaims = s.bonusClaims;
            next.trackClock = s.trackClock;
        }
    }
}

std::vector<Candidate> choices(const State& s, const std::vector<Action>& actions) {
    std::vector<Candidate> result;
    result.reserve(actions.size());
    scoreActions(s, actions, [&](int i, double score) { result.push_back({i, score}); });
    std::stable_sort(result.begin(), result.end(), [](const Candidate& a, const Candidate& b) { return a.score > b.score; });
    return result;
}

bool interchangeable(const Action& a, const Action& b, const State& s) {
    const auto& dice = s.players[s.active].dice;
    const bool sameDie = a.die == b.die || (a.die >= 0 && b.die >= 0 && dice[a.die] == dice[b.die]);
    return sameDie && std::tie(a.kind, a.depot, a.tile, a.cell, a.discard, a.good, a.mask, a.depot2) ==
                      std::tie(b.kind, b.depot, b.tile, b.cell, b.discard, b.good, b.mask, b.depot2);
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

    std::optional<int> solve(const State& s, int alpha, int beta, int* pick = nullptr) {
        if ((nodes++ % 64 == 0) && Clock::now() >= deadline) return std::nullopt;
        if (s.finished) {
            const int diff = s.players[root].score - s.players[1 - root].score;
            if (diff != 0) return 2 * diff;
            return ranking(s).front() == root ? 1 : -1;
        }
        const auto moves = legalActions(s);
        const auto& p = s.players[s.active];
        const bool doubles = !p.used[0] && !p.used[1] && p.dice[0] == p.dice[1];
        const bool maximize = s.active == root;
        int best = maximize ? std::numeric_limits<int>::min() : std::numeric_limits<int>::max();
        State next = s;
        // Try scoring moves first. Keep blocking moves even when they do not
        // score directly: taking the opponent's only tile can decide the game.
        for (Kind kind : {Kind::Place, Kind::Collect, Kind::Sell, Kind::End, Kind::Workers,
                          Kind::Skip, Kind::Take, Kind::Buy}) {
            for (int i = 0; i < static_cast<int>(moves.size()); ++i) {
                const Action& a = moves[i];
                if (a.kind != kind || (doubles && a.die == 1)) continue;
                // No opponent remains to block. Ending beats buying a useless
                // tile, and recruiting beats using the last die to take one.
                if (kind == Kind::Buy && p.used[0] && p.used[1] && s.turnIndex == 1) continue;
                if (kind == Kind::Take && s.turnIndex == 1 && (p.used[0] || p.used[1]) && a.die >= 0) continue;
                next = s;
                apply(next, a);
                const auto result = solve(next, alpha, beta);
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
bool sameTurnPosition(const State& a, const State& b) {
    const auto& p = a.players[a.active];
    const auto& q = b.players[b.active];
    auto sameTile = [](const Tile& x, const Tile& y) {
        return std::tie(x.color, x.kind, x.count) == std::tie(y.color, y.kind, y.count);
    };
    if (a.effect != b.effect || a.bought != b.bought || p.used != q.used || p.goods != q.goods ||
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

double routeValue(const State& s, const Player& p, std::array<int, 6> supplyLeft);
std::array<int, 6> remainingSupply(const State& s);

// Keep the best partial lines at each depth. Apply only public effects so the
// planning copy can always choose End (even if the real engine auto-ends).
// Completed lines compete on their final value, regardless of chain length.
int turnPlan(const State& s, const std::vector<Action>& legal, int width, State* beforeEnd = nullptr,
             bool planRoutes = false) {
    struct Line { State state; int first; };
    struct Step { int parent, first; Action action; double score; };
    std::vector<Line> lines, next;
    lines.reserve(width);
    next.reserve(width);
    lines.push_back({s, -1});
    std::vector<Step> steps;
    Candidate best{-1, -std::numeric_limits<double>::infinity()};
    while (!lines.empty()) {
        steps.clear();
        for (int j = 0; j < static_cast<int>(lines.size()); ++j) {
            const auto& line = lines[j];
            const auto& state = line.state;
            const auto& p = state.players[state.active];
            const bool doubles = !p.used[0] && !p.used[1] && p.dice[0] == p.dice[1];
            const auto follow = line.first < 0 ? std::vector<Action>{} : legalActions(state);
            const auto& moves = line.first < 0 ? legal : follow;
            scoreActions(state, moves, [&](int i, double score) {
                const Action& move = moves[i];
                if (doubles && move.die == 1) return;
                const int first = line.first < 0 ? i : line.first;
                if (move.kind == Kind::End) {
                    // Compare the routes opened by the whole chain, before
                    // revealing any future dice or market tiles.
                    if (planRoutes && !(state.phase == 5 && state.round == 5))
                        score += routeValue(state, p, remainingSupply(state));
                    if (score > best.score) {
                        best = {first, score};
                        if (beforeEnd) *beforeEnd = state;
                    }
                } else {
                    steps.push_back({j, first, move, score});
                }
            });
        }
        std::stable_sort(steps.begin(), steps.end(), [](const Step& a, const Step& b) {
            return a.score > b.score;
        });
        next.clear();
        for (const Step& step : steps) {
            State child = lines[step.parent].state;
            applyActionEffects(child, step.action);
            if (std::any_of(next.begin(), next.end(), [&](const Line& other) {
                return sameTurnPosition(child, other.state);
            })) continue;
            next.push_back({std::move(child), step.first});
            if (static_cast<int>(next.size()) == width) break;
        }
        lines.swap(next);
    }
    return best.index;
}

bool freshTurn(const State& s) {
    const auto& used = s.players[s.active].used;
    return !used[0] && !used[1] && !s.bought && s.effect == Effect::None;
}

// A path already identifies the previous public position and the action taken.
// Only a round change can add different observations after that same action.
// Keep the order within depots: action.tile addresses a slot in that order.
using Reveal = std::vector<std::uint8_t>;

Reveal revealedAfter(const State& s, int phase, int round) {
    Reveal reveal;
    if (phase == s.phase && round == s.round) return reveal;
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

struct Outcome {
    std::size_t child = 0; // tree index zero is reserved for the root
    int firstMove = -1;
    double firstTotal = 0;
};

struct Edge {
    Action action;
    int legalIndex;
    int visits = 0;
    double total = 0; // margin for the player making this decision
    std::map<Reveal, Outcome> outcomes;

    Edge(const Action& action, int index) : action(action), legalIndex(index) {}
};

struct InformationSet {
    int visits = 0;
    std::vector<Edge> edges;
};

void expand(InformationSet& node, const State& s, const std::vector<Action>& legal) {
    if (legal.size() == 1) {
        node.edges.emplace_back(legal.front(), 0);
        return;
    }
    const Player& p = s.players[s.active];
    const bool equalDice = !p.used[0] && !p.used[1] && p.dice[0] == p.dice[1];
    node.edges.reserve(legal.size());
    for (const Candidate& c : choices(s, legal)) {
        const Action& a = legal[c.index];
        if (equalDice && a.die == 1) continue;
        node.edges.emplace_back(a, c.index);
    }
}

Edge& selectEdge(InformationSet& node) {
    // Introduce further moves as evidence accumulates, including moves that
    // started below the heuristic shortlist.
    const int limit = 2 + static_cast<int>(1.5 * std::sqrt(node.visits));
    const int width = std::min(limit, static_cast<int>(node.edges.size()));
    const double exploration = 5.0 * std::sqrt(std::log1p(node.visits));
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

DuelOutlook outlook(const State& s, int id) {
    const Player& p = s.players[id];
    const Estate e = inspect(p);
    const auto& cells = board(p.map);
    const int diceLeft = 2 * ((5 - s.phase) * 5 + 6 - s.round);
    const double horizon = (diceLeft + 1) / 51.0;
    std::array<int, 6> missing{};
    for (int i = 0; i < 37; ++i)
        if (!p.estate[i]) ++missing[static_cast<int>(cells[i].color)];

    DuelOutlook result;
    // Only unclaimed points count. An opponent finishing first reduces the
    // remaining prize from five to two. Knowledge 26 adds two on completion.
    auto prize = [&](int color) {
        if (s.bonusClaims[color] >= 2) return 0;
        return (s.bonusClaims[color] == 0 ? 5 : 2) + 2 * p.knowledge[26];
    };
    for (int c = 0; c < 6; ++c) {
        if (missing[c] == 1) result.bonus += 0.33 * prize(c);
        if (missing[c] == 2 && diceLeft >= 4) result.bonus += 0.12 * prize(c);
    }

    // endPoints already scores installed knowledge. Count only the marginal
    // payoff of one more matching building, new species or sale.
    auto synergy = [&](const Tile& t) {
        if (t.color == Color::Building) {
            for (int k = 16; k <= 23; ++k)
                if (p.knowledge[k] && scoringBuilding(k) == t.kind) return 4;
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
    auto opportunity = [&](const Tile& t, int depot) {
        Destinations sites;
        destinations(s, p, e, t, horizon, sites);
        const int c = static_cast<int>(t.color);
        const double extra = 0.47 * (synergy(t) + (missing[c] == 1 ? prize(c) : 0));
        const bool buy = p.silver >= 2 && (depot == 6 || p.knowledge[6]);
        double best = 0, base = 0;
        for (auto site : sites) {
            if (site.cell < 0) continue;
            base = std::max(base, site.value);
            for (int die : {0, 1}) {
                const int cost = placementWorkerCost(p, die, site.cell);
                if (cost > p.workers) continue;
                if (depot < 0) best = std::max(best, site.value + extra - 0.6 * cost);
                else {
                    if (buy) best = std::max(best, site.value + extra - 0.6 * cost - 1.0);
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

double strategicLead(const State& s) {
    const auto first = outlook(s, s.active);
    const auto second = outlook(s, 1 - s.active);
    // Acting first is most valuable on a fresh market or when both players
    // can take and build the same high-value tile.
    const bool contested = first.depot >= 0 && first.depot == second.depot && first.tile == second.tile;
    const double initiative = (s.round == 1 ? 1.5 : 0.5) +
        (contested ? 0.35 * std::min(first.bestOffer, second.bestOffer) : 0.0);
    const double lead = first.bonus - second.bonus + 0.4 * (first.bestOffer - second.bestOffer) + initiative;
    return s.active == 0 ? lead : -lead;
}

// Shortest expansion routes from the current estate. Only score a region
// once, even if there are several ways to enter it. No map-specific priorities.
double routeValue(const State& s, const Player& p, std::array<int, 6> supplyLeft) {
    const auto& cells = board(p.map);
    const auto& groups = regions(p.map);
    const auto& adjacent = neighbors();
    std::array<int, 37> distance{}, queue{};
    int tail = 0;
    for (int i = 0; i < 37; ++i) {
        if (p.estate[i]) queue[tail++] = i;
        else distance[i] = -1;
    }
    if (!tail) return 0;
    for (int head = 0; head < tail; ++head) {
        const int cell = queue[head];
        for (int n : adjacent[cell]) {
            if (distance[n] >= 0) continue;
            distance[n] = distance[cell] + 1;
            queue[tail++] = n;
        }
    }
    for (const auto& t : p.storage) ++supplyLeft[static_cast<int>(t.color)];
    const int rounds = 5 * (5 - s.phase) + 6 - s.round;
    double result = 0;
    for (int i = 0; i < 37; ++i) {
        const auto& group = groups[i];
        if (i != group.front()) continue;
        int missing = 0, nearest = 37;
        for (int n : group) {
            if (p.estate[n]) continue;
            ++missing;
            nearest = std::min(nearest, distance[n]);
        }
        if (!missing) continue;
        const int size = static_cast<int>(group.size());
        const int cost = nearest - 1 + missing;
        // One placement per round is a pace estimate, not a legality test.
        // Discount the partial credit already present in estateValue.
        const double feasible = missing > supplyLeft[static_cast<int>(cells[i].color)]
            ? 0.0 : std::min(1.0, static_cast<double>(rounds) / cost);
        const double partial = regionValue(size - missing, size, s.phase);
        result -= (1 - feasible) * partial * std::min(1.0, rounds / 2.0);
        const double gain = regionValue(size, size, s.phase) - partial;
        result += feasible * 0.20 * gain / (cost * cost);
    }
    return result;
}

std::array<int, 6> remainingSupply(const State& s) {
    // An upper bound from the public inventory, independent of bag order.
    std::array<int, 6> available{};
    for (const auto& depot : s.depots)
        for (const auto& t : depot) ++available[static_cast<int>(t.color)];
    if (s.phase < 5)
        for (const auto& bag : s.bags)
            for (const auto& t : bag) ++available[static_cast<int>(t.color)];
    return available;
}

double projectedLead(const State& s) {
    if (s.finished) return s.players[0].score - s.players[1].score;
    const auto available = remainingSupply(s);
    return value(s, 0) - value(s, 1) + strategicLead(s)
        + routeValue(s, s.players[0], available) - routeValue(s, s.players[1], available);
}

// Both players act on visible offers and dice. Only apply() reveals the
// next roll or replenishes the market in this sampled world.
void playRounds(State& s, int rounds) {
    while (!s.finished && rounds > 0) {
        const int round = s.round;
        const auto moves = legalActions(s);
        apply(s, moves[heuristicFirstAction(s, moves)]);
        if (s.round != round) --rounds;
    }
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
    // From round 22 onward the short search already reaches settlement.
    const bool paired = version == DuelSearch::V0_5 && (root.phase < 5 || root.round == 1);
    if (budget.maxSimulations <= 0 || budget.time.count() <= 0) return 0;
    canonicalizeSupply(root);
    std::deque<InformationSet> tree(1); // stable addresses for the visited edges
    expand(tree.front(), root, legal);
    auto& rootEdges = tree.front().edges;
    if (puct) {
        rootEdges.erase(std::remove_if(rootEdges.begin(), rootEdges.end(), [&](const Edge& e) {
            return puct->priors[e.legalIndex] == 0;
        }), rootEdges.end());
        if (rootEdges.empty()) throw std::invalid_argument("missing represented PUCT move");
    }
    if (duel) {
        const int first = turnPlan(root, legal, 6, nullptr, paired);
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
    if (tree.front().edges.size() == 1) {
        int index = tree.front().edges.front().legalIndex;
        if (visits) (*visits)[index] = 1;
        return index;
    }
    if (puct && std::chrono::steady_clock::now() - start >= budget.time)
        return puct->select(tree.front()).legalIndex;
    std::mt19937 random(seed);
    std::vector<std::uint32_t> worldSeeds;
    State s;
    std::vector<std::pair<double*, int>> path;

    // Screen and compare with the same four-round evaluation.
    auto simulate = [&](Edge* edge, std::uint32_t world) {
        InformationSet* node = &tree.front();
        s = root;
        if (root.phase != 5 || root.round != 5) shuffleWorld(s, world);
        path.clear();
        int remaining = 2;
        Outcome* deferred = nullptr;
        for (int step = 0; step < 64; ++step) {
            const int actor = s.active, phase = s.phase, round = s.round;
            Action action;
            if (node) {
                if (step != 0) edge = &selectEdge(*node);
                action = edge->action;
                ++node->visits;
                ++edge->visits;
                path.emplace_back(&edge->total, actor);
            } else {
                const auto moves = legalActions(s);
                int pick;
                if (duel && freshTurn(s)) {
                    // Continue from the chosen full line. End now advances the
                    // original sampled world, including any new public reveal.
                    State complete;
                    pick = turnPlan(s, moves, 2, &complete, paired);
                    s = std::move(complete);
                    action = Action{Kind::End};
                } else {
                    pick = heuristicFirstAction(s, moves);
                    action = moves[pick];
                }
                if (deferred) { deferred->firstMove = pick; deferred = nullptr; }
            }
            apply(s, action);
            // Count round boundaries in duel search so changing initiative can't
            // leave an opponent's two dice unplayed on just one branch.
            const bool roundEnded = s.phase != phase || s.round != round;
            const bool boundary = duel ? roundEnded : (actor == root.active && (s.active != actor || roundEnded));
            if (s.finished || (boundary && --remaining == 0)) break;

            if (!node || edge->visits == 1) {
                node = nullptr;
                continue;
            }

            auto [it, fresh] = edge->outcomes.try_emplace(revealedAfter(s, phase, round));
            Outcome& outcome = it->second;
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
                expand(child, s, legalActions(s));
                if (!fresh) {
                    const auto first = std::find_if(child.edges.begin(), child.edges.end(),
                        [&](const Edge& e) { return e.legalIndex == outcome.firstMove; });
                    if (first == child.edges.end()) throw std::logic_error("missing first rollout move");
                    child.visits = first->visits = 1;
                    first->total = outcome.firstTotal;
                }
            }
            node = &tree[outcome.child];
        }
        std::array<double, 4> margins;
        if ((version == DuelSearch::V0_4 || version == DuelSearch::V0_5) && !s.finished) {
            // Keep a short estimate to limit noise from future rolls. If a
            // continuation reaches settlement, use the exact score instead.
            const double near = projectedLead(s);
            playRounds(s, 2);
            const double far = projectedLead(s);
            const double lead = s.finished ? far : (near + far) * 0.5;
            margins = {lead, -lead, 0, 0};
        } else {
            margins = leafMargins(s, learnedValue);
        }
        if (version == DuelSearch::V3 && !s.finished) {
            const double lead = strategicLead(s);
            margins[0] += lead;
            margins[1] -= lead;
        }
        if (puct) puct->total += margins[root.active];
        for (auto [total, actor] : path) *total += margins[actor];
        if (stats) stats->simulations = tree.front().visits;
        return margins[root.active];
    };

    using Clock = std::chrono::steady_clock;
    const auto deadline = start + budget.time;
    const auto screenUntil = paired ? start + (deadline - start) * 2 / 3 : deadline;
    const int screenLimit = paired ? budget.maxSimulations - budget.maxSimulations / 3 : budget.maxSimulations;
    auto& node = tree.front();
    while (node.visits < screenLimit && Clock::now() < screenUntil) {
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
    auto less = [](const Edge& a, const Edge& b) {
        return std::tie(a.visits, a.total) < std::tie(b.visits, b.total);
    };
    const int first = std::max_element(rootEdges.begin(), rootEdges.end(), less)->legalIndex;
    if (stats) stats->shortChoice = first;
    if (visits) for (const auto& e : rootEdges) (*visits)[e.legalIndex] = e.visits;
    if (!paired || node.visits >= budget.maxSimulations || Clock::now() >= deadline) return first;

    // Freeze the shortlist and its short-search estimates. Only compare
    // complete batches: every finalist faces exactly the same unseen draws.
    std::vector<Edge*> finalists;
    for (auto& e : rootEdges) if (e.visits) finalists.push_back(&e);
    if (finalists.size() < 2) return first;
    std::stable_sort(finalists.begin(), finalists.end(), [&](auto a, auto b) { return less(*b, *a); });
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

} // namespace

int searchStartingCastle(int map) {
    const auto& cells = board(map);
    std::vector<int> starts;
    for (int i = 0; i < 37; ++i)
        if (cells[i].color == Color::Castle) starts.push_back(i);
    std::vector<int> totals(starts.size());
    // No access to the live seed, opening roll or supply. Use common draws
    // for every candidate and swap seats against the same reference start.
    std::mt19937 samples(0x64756368u);
    for (int trial = 0; trial < 64; ++trial) {
        const auto seed = samples();
        const int other = starts[trial % starts.size()];
        for (int seat : {0, 1}) {
            for (std::size_t i = 0; i < starts.size(); ++i) {
                if (starts[i] == other) continue; // Identical starts cancel on the seat swap.
                std::vector<int> castles(2, other);
                castles[seat] = starts[i];
                auto game = newGame(2, seed, {map, map}, castles);
                playRounds(game, 25);
                totals[i] += game.players[seat].score - game.players[1 - seat].score;
            }
        }
    }
    return starts[std::max_element(totals.begin(), totals.end()) - totals.begin()];
}

State publicSearchWorld(const State& state, unsigned sample) {
    return sampledWorld(state, publicSeed(state) ^ (0x9e3779b9u * (sample+1)));
}

int heuristicFirstAction(const State& state, const std::vector<Action>& legal) {
    if (legal.size() == 1) return 0;
    Candidate best{-1, -std::numeric_limits<double>::infinity()};
    scoreActions(state, legal, [&](int i, double score) {
        if (score > best.score) best = {i, score};
    });
    return best.index;
}

std::vector<int> heuristicActionOrder(const State& state, const std::vector<Action>& legal) {
    std::vector<int> order;
    for (const auto& candidate : choices(state, legal)) order.push_back(candidate.index);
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
    if (difficulty >= 3 && state.players.size() != 2)
        throw std::invalid_argument("价值模型只支持双人局。");
    const auto legal = legalActions(state);
    if (legal.empty()) return -1;
    if (legal.size() == 1) return 0;

    const auto seed = publicSeed(state);
    if (difficulty == 2 || difficulty == 4) {
        if (difficulty == 4 || state.players.size() != 2) version = DuelSearch::V1;
        if (budget.maxSimulations <= 0 || budget.time.count() <= 0) return 0;
        if (version != DuelSearch::V1 && state.phase == 5 && state.round == 5) {
            // Leave time for a normal search if a large endgame cannot be proven.
            FinalRound solver{start + budget.time * 4 / 5, state.active};
            int pick = -1;
            if (solver.solve(state, std::numeric_limits<int>::min(), std::numeric_limits<int>::max(), &pick))
                return pick;
        }
        return informationSetSearch(state, legal, seed, budget, start, difficulty == 4, version,
                                    nullptr, {}, 0, stats);
    }
    const State world = sampledWorld(state, seed);
    const auto ordered = choices(world, legal);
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
