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
    for (int i = 0; i < 37; ++i) {
        if (!p.estate[i]) continue;
        const Tile& t = *p.estate[i];
        ++e.colorCount[static_cast<int>(t.color)];
        for (int n : neighbors()[i]) e.open[n] = true;
        for (int n : regions(p.map)[i]) {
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
    int cell = -1;
    double value = 0;
};

// Reserve tiles can compete for the same space, and identical buildings for
// the same city. Entry zero means waiting for future expansion.
struct Destinations {
    std::array<Destination, 38> entries{};
    int size = 1;
    const Destination* begin() const { return entries.data(); }
    const Destination* end() const { return begin() + size; }
};

Destinations destinations(const State& s, const Player& p, const Estate& e, const Tile& t, double horizon) {
    Destinations options{};
    options.entries[0].value = 0.65 * horizon;
    const double benefit = tileBenefit(s, p, e, t, horizon);
    const auto& cells = board(p.map);
    for (int i = 0; i < 37; ++i) {
        if (!e.open[i] || p.estate[i] || cells[i].color != t.color) continue;
        if (t.color == Color::Building && !p.knowledge[1] && (e.cityBuildings[i] & (1 << t.kind))) continue;
        const int size = static_cast<int>(regions(p.map)[i].size());
        const int filled = e.regionFill[i];
        const double gain = regionValue(filled + 1, size, s.phase) - regionValue(filled, size, s.phase);
        double animals = 0;
        if (t.color == Color::Pasture) {
            for (int n : regions(p.map)[i]) {
                if (p.estate[n] && p.estate[n]->kind == t.kind)
                    animals += p.estate[n]->count + (p.knowledge[7] ? 1 : 0);
            }
        }
        options.entries[options.size++] = {i, 0.8 + 0.47 * (gain + benefit + animals)};
    }
    return options;
}

double stockValue(const State& s, const Player& p, const Estate& e, int diceLeft, double horizon) {
    if (p.storage.empty()) return 0;
    std::array<Destinations, 3> options{};
    for (std::size_t j = 0; j < p.storage.size(); ++j)
        options[j] = destinations(s, p, e, p.storage[j], horizon);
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
double value(const State& s, int id) {
    const Player& p = s.players[id];
    if (s.finished) {
        const auto places = ranking(s);
        return p.score - 0.01 * (std::find(places.begin(), places.end(), id) - places.begin());
    }
    const int roundsLeft = 5 * (5 - s.phase) + 5 - s.round;
    const int diceLeft = roundsLeft * 2 + remainingDice(s, id);
    const double horizon = (diceLeft + 1) / 51.0;
    const Estate e = inspect(p);
    double v = p.score + endPoints(p).total() + diceLeft * dieValue;
    v += std::min(p.workers, 3) * (0.9 * std::min(1.0, diceLeft / 3.0));
    v += std::min(p.silver, 4) * (0.55 * std::min(1.0, diceLeft / 3.0));
    v += e.colorCount[static_cast<int>(Color::Mine)] * (6 - s.phase) * (p.knowledge[2] ? 2.1 : 1.35);
    for (int k = 1; k <= 14; ++k)
        if (p.knowledge[k]) v += knowledgeValue(p, e, k, horizon);
    for (int i = 0; i < 37; ++i) {
        const auto& region = regions(p.map)[i];
        const int size = static_cast<int>(region.size());
        if (i == *std::min_element(region.begin(), region.end()) && e.regionFill[i] != size)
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

State shuffleWorld(State s, std::uint32_t seed) {
    s.rng.seed(seed);
    for (auto& bag : s.bags) std::shuffle(bag.begin(), bag.end(), s.rng);
    std::shuffle(s.goodsBag.begin(), s.goodsBag.end(), s.rng);
    return s;
}

State sampledWorld(State s, std::uint32_t seed) {
    canonicalizeSupply(s);
    return shuffleWorld(std::move(s), seed);
}

struct Candidate { int index; double score; };

std::vector<Candidate> choices(const State& s, const std::vector<Action>& actions) {
    std::vector<Candidate> result;
    result.reserve(actions.size());
    for (int i = 0; i < static_cast<int>(actions.size()); ++i) {
        State next = s;
        apply(next, actions[i]);
        result.push_back({i, value(next, s.active)});
    }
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
        a = legal.size() == 1 ? legal.front() : legal[choices(s, legal).front().index];
    }
    const double baseline = margin(s, actor);
    if (!learnedValue || s.finished) return baseline;
    // The fast policy uses half the learned correction at a turn boundary.
    return 0.5 * baseline + 0.5 * predictedFinalMargin(s, actor);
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

struct Edge {
    Action action;
    int legalIndex;
    int visits = 0;
    double total = 0; // margin for the player making this decision
    std::map<Reveal, std::size_t> outcomes;

    Edge(const Action& action, int index) : action(action), legalIndex(index) {}
};

struct InformationSet {
    int visits = 0;
    std::vector<Edge> edges;
};

bool canRevealRound(const State& s) {
    const auto& used = s.players[s.active].used;
    return s.turnIndex + 1 == static_cast<int>(s.players.size()) && (used[0] || used[1]) &&
           (s.phase != 5 || s.round != 5);
}

// Score moves on a separate public-seeded sample when they can reveal a new
// round. The policy must not inspect the tree simulation's future.
std::vector<Candidate> publicChoices(const State& s, const std::vector<Action>& legal) {
    if (!canRevealRound(s)) return choices(s, legal);
    return choices(sampledWorld(s, publicSeed(s)), legal);
}

void expand(InformationSet& node, const State& s, const std::vector<Action>& legal) {
    if (legal.size() == 1) {
        node.edges.emplace_back(legal.front(), 0);
        return;
    }
    const Player& p = s.players[s.active];
    const bool equalDice = !p.used[0] && !p.used[1] && p.dice[0] == p.dice[1];
    for (const Candidate& c : publicChoices(s, legal)) {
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

int informationSetSearch(State root, const std::vector<Action>& legal, std::uint32_t seed,
                         MctsBudget budget, std::chrono::steady_clock::time_point start, bool learnedValue,
                         std::vector<int>* visits = nullptr) {
    if (budget.maxSimulations <= 0 || budget.time.count() <= 0) return 0;
    canonicalizeSupply(root);
    std::deque<InformationSet> tree(1); // stable addresses for the visited edges
    expand(tree.front(), root, legal);
    if (tree.front().edges.size() == 1) {
        int index = tree.front().edges.front().legalIndex;
        if (visits) (*visits)[index] = 1;
        return index;
    }
    std::mt19937 random(seed);
    std::vector<std::uint32_t> worldSeeds;

    // Finish each simulation before using its visits and payoff together.
    while (tree.front().visits < budget.maxSimulations && std::chrono::steady_clock::now() - start < budget.time) {
        InformationSet* node = &tree.front();
        Edge* edge = &selectEdge(*node);
        // The n-th visit to each root move gets the same fresh draw. This
        // reduces dice noise when comparing moves with few samples.
        const auto sample = static_cast<std::size_t>(edge->visits);
        if (sample == worldSeeds.size()) worldSeeds.push_back(random());
        State s = shuffleWorld(root, worldSeeds[sample]);
        std::vector<std::pair<Edge*, int>> path;
        int ownTurns = 2;
        for (int step = 0; step < 64; ++step) {
            const int actor = s.active, phase = s.phase, round = s.round;
            Action action;
            if (node) {
                if (node->edges.empty()) expand(*node, s, legalActions(s));
                if (step != 0) edge = &selectEdge(*node);
                action = edge->action;
                ++node->visits;
                ++edge->visits;
                path.emplace_back(edge, actor);
            } else {
                const auto moves = legalActions(s);
                action = moves.size() == 1 ? moves.front() : moves[publicChoices(s, moves).front().index];
            }
            apply(s, action);
            const bool turnEnded = s.active != actor || s.phase != phase || s.round != round;
            if (s.finished || (turnEnded && actor == root.active && --ownTurns == 0)) break;

            if (node && edge->visits > 1) {
                auto child = edge->outcomes.try_emplace(revealedAfter(s, phase, round), tree.size());
                if (child.second) tree.emplace_back();
                node = &tree[child.first->second];
            } else {
                node = nullptr; // first visit to an edge: finish with the public rollout policy
            }
        }
        const auto margins = leafMargins(s, learnedValue);
        for (auto [visited, actor] : path) visited->total += margins[actor];
    }
    const auto& edges = tree.front().edges;
    if (visits) for (const auto& e : edges) (*visits)[e.legalIndex] = e.visits;
    return std::max_element(edges.begin(), edges.end(), [](const Edge& a, const Edge& b) {
        return std::tie(a.visits, a.total) < std::tie(b.visits, b.total);
    })->legalIndex;
}

} // namespace

int teacherAction(const State& state, MctsBudget budget, std::vector<int>& visits) {
    const auto start = std::chrono::steady_clock::now();
    const auto moves = legalActions(state);
    visits.assign(moves.size(), 0);
    if (moves.empty()) return -1;
    if (moves.size() == 1) { visits[0] = 1; return 0; }
    return informationSetSearch(state, moves, publicSeed(state), budget, start, false, &visits);
}

double heuristicPlayerValue(const State& state, int seat) {
    return value(state, seat);
}

int choose_action(const State& state, int difficulty, MctsBudget budget) {
    const auto start = std::chrono::steady_clock::now();
    if (difficulty >= 3 && state.players.size() != 2)
        throw std::invalid_argument("价值模型只支持双人局。");
    const auto legal = legalActions(state);
    if (legal.empty()) return -1;
    if (legal.size() == 1) return 0;

    const auto seed = publicSeed(state);
    if (difficulty == 2 || difficulty == 4)
        return informationSetSearch(state, legal, seed, budget, start, difficulty == 4);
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
