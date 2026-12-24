#include "game.hpp"
#include <algorithm>
#include <cstdlib>
#include <numeric>
#include <stdexcept>
#include <tuple>

namespace burgundy {
namespace {

// Use a specified shuffle so the same seed and action indices replay on every platform.
unsigned below(std::mt19937& rng, unsigned bound) {
    const unsigned threshold = (0u - bound) % bound;
    unsigned roll;
    do { roll = rng(); } while (roll < threshold);
    return roll % bound;
}

template <typename T>
void shuffle(std::vector<T>& values, std::mt19937& rng) {
    for (unsigned i = values.size(); i > 1; --i)
        std::swap(values[i - 1], values[below(rng, i)]);
}

template <typename T>
T draw(std::vector<T>& bag) {
    if (bag.empty()) throw std::logic_error("exhausted tile supply");
    T result = bag.back();
    bag.pop_back();
    return result;
}

int countOccupied(const Player& p) {
    return std::count_if(p.estate.begin(), p.estate.end(), [](const auto& tile){ return tile.has_value(); });
}

int countTypes(const std::array<int,6>& values) {
    return std::count_if(values.begin(), values.end(), [](int n){ return n > 0; });
}

int colorIndex(Color color) { return static_cast<int>(color); }

void preparePhase(State& s) {
    int inns = 0;
    if (s.expansions & Inns) {
        inns = 1 + std::count_if(s.depots[6].begin(), s.depots[6].end(),
                                 [](const Tile& t) { return t.color == Color::Inn; });
    }
    for (auto& depot : s.depots) depot.clear();
    int n = s.players.size();
    for (int d = 0; d < 6; ++d) {
        for (Color color : depotColors(n, d, s.phase))
            s.depots[d].push_back(draw(s.bags[colorIndex(color)]));
    }
    for (int i = 0; i < blackCount(n); ++i) s.depots[6].push_back(draw(s.bags[6]));
    s.depots[6].insert(s.depots[6].end(), inns, Tile{Color::Inn});
    for (int& good : s.phaseGoods) good = draw(s.goodsBag);
}

void fillTrackOrder(const PublicState& s, std::vector<int>& result) {
    result.resize(s.players.size());
    std::iota(result.begin(), result.end(), 0);
    std::sort(result.begin(), result.end(), [&](int a, int b){
        const auto& p = s.players[a];
        const auto& q = s.players[b];
        return std::tie(p.ships, p.knowledge[27], p.trackTie) > std::tie(q.ships, q.knowledge[27], q.trackTie);
    });
}

void beginRound(PublicState& s) {
    fillTrackOrder(s, s.order);
    s.turnIndex = 0;
    s.active = s.order.front();
    for (auto& p : s.players) p.used.fill(false);
}

bool endTurn(PublicState& s) {
    s.bought = false;
    s.usedKnowledge6 = false;
    s.effect = Effect::None;
    if (s.turnIndex + 1 < static_cast<int>(s.order.size())) {
        s.active = s.order[++s.turnIndex];
        return false;
    }
    if (s.round == 5) {
        for (auto& p : s.players) {
            for (const auto& tile : p.estate) {
                if (tile && tile->color == Color::Mine) {
                    ++p.silver;
                    p.workers += p.knowledge[2];
                }
            }
        }
        if (s.phase == 5) {
            s.finished = true;
            for (auto& p : s.players) {
                p.finalPoints = endPoints(p);
                p.score += p.finalPoints.total();
            }
            return false;
        }
        ++s.phase;
        s.round = 1;
    } else {
        ++s.round;
    }
    beginRound(s);
    return true;
}

bool canHire(const Player& p) { return p.knowledge[28] && p.silver > 0; }

int rollCost(const Player& p, int roll, int target, bool freeStep) {
    const int distance = std::abs(roll - target);
    const int steps = std::max(0, std::min(distance, 6 - distance) - int(freeStep));
    return p.knowledge[8] ? (steps + 1) / 2 : steps;
}

int workerCost(const Player& p, int die, int target, bool freeStep) {
    return die == -1 ? 0 : rollCost(p, p.dice[die], target, freeStep);
}

bool freePlacementStep(const Player& p, Color color) {
    switch (color) {
        case Color::Building: return p.knowledge[9];
        case Color::Ship:
        case Color::Pasture: return p.knowledge[10];
        default: return p.knowledge[11];
    }
}

bool allowedBonusTile(Effect effect, Color color) {
    switch (effect) {
        case Effect::Workshop: return color == Color::Building;
        case Effect::Church: return color == Color::Castle || color == Color::Mine || color == Color::Knowledge;
        case Effect::Market: return color == Color::Pasture || color == Color::Ship;
        default: return true;
    }
}

void takeOptions(const PublicState& s, int die, std::vector<Action>& out, const Purchases* purchase = nullptr) {
    const Player& p = s.players[s.active];
    const int start = purchase && !purchase->numbered() ? 6 : 0;
    const int end = purchase && purchase->silver ? 7 : 6;
    for (int d = start; d < end; ++d) {
        int cost = purchase ? purchase->workerCost(d) : depotWorkerCost(p, die, d);
        if (cost > p.workers) continue;
        for (int t = 0; t < static_cast<int>(s.depots[d].size()); ++t) {
            // Identical inns form one buyable stack at the end of the market.
            if (t && s.depots[d][t].color == Color::Inn && s.depots[d][t-1].color == Color::Inn) continue;
            if (purchase && !purchase->allows(d, s.depots[d][t])) continue;
            if (!allowedBonusTile(s.effect, s.depots[d][t].color)) continue;
            Action a;
            a.kind = purchase ? Kind::Buy : Kind::Take;
            a.die = die; a.depot = d; a.tile = t; a.workers = cost;
            if (p.storage.size() < 3) {
                out.push_back(a);
            } else {
                for (a.discard = 0; a.discard < 3; ++a.discard) out.push_back(a);
            }
        }
    }
}

void placementOptions(const Player& p, int die, std::vector<Action>& out, const PlacementIndex& sites) {
    for (int t = 0; t < static_cast<int>(p.storage.size()); ++t) {
        const Tile& tile = p.storage[t];
        const auto cells = sites.open & sites.allowed(p, tile);
        for (CellMask mask = cells; mask; mask &= mask - 1) {
            const int i = firstCell(mask);
            int cost = placementWorkerCost(p, die, i);
            if (cost > p.workers) continue;
            Action a;
            a.kind = Kind::Place; a.die = die; a.tile = t; a.cell = i; a.workers = cost;
            out.push_back(a);
        }
    }
}

void saleOptions(const Player& p, int die, std::vector<Action>& out) {
    for (int good = 0; good < 6; ++good) {
        if (!p.goods[good]) continue;
        int cost = saleWorkerCost(p, die, good);
        if (cost > p.workers) continue;
        Action a;
        a.kind = Kind::Sell; a.die = die; a.good = good; a.workers = cost;
        out.push_back(a);
    }
}

void regularOptions(const PublicState& s, int die, std::vector<Action>& out, const PlacementIndex& sites) {
    const Player& p = s.players[s.active];
    takeOptions(s, die, out);
    placementOptions(p, die, out, sites);
    saleOptions(p, die, out);
    Action recruit;
    recruit.kind = Kind::Workers; recruit.die = die;
    out.push_back(recruit);
}

int bits(int n) {
    int count = 0;
    while (n) { n &= n - 1; ++count; }
    return count;
}

void shippingOptions(const PublicState& s, std::vector<Action>& out) {
    const Player& p = s.players[s.active];
    int owned = 0;
    for (int g = 0; g < 6; ++g) if (p.goods[g]) owned |= 1 << g;
    bool allowEmpty = true;
    for (int d = 0; d < 6; ++d) {
        for (int pair = 0; pair <= int(p.knowledge[5]); ++pair) {
            int other = pair ? (d + 1) % 6 : -1;
            int offered = 0;
            for (int g = 0; g < 6; ++g)
                if (s.depotGoods[d][g] || (pair && s.depotGoods[other][g])) offered |= 1 << g;
            int novel = offered & ~owned;
            int slots = std::min(bits(novel), 3 - bits(owned));
            // Choose all existing types, then as many new types as the warehouse admits.
            for (int subset = novel;; subset = (subset - 1) & novel) {
                int mask = (offered & owned) | subset;
                if (bits(subset) == slots && (mask || allowEmpty)) {
                    Action a;
                    a.kind = Kind::Collect; a.depot = d; a.depot2 = other; a.mask = mask;
                    out.push_back(a);
                    if (!mask) allowEmpty = false;
                }
                if (!subset) break;
            }
        }
    }
}

PlacementPoints scoreRegion(PublicState& s, Player& p, Color color, int cell) {
    const auto& region = regions(p.map)[cell];
    for (int i : region) if (!p.estate[i]) return {};
    int size = region.size();
    if (size < 8 && std::any_of(region.begin(), region.end(),
            [&](int i) { return p.estate[i]->color == Color::Inn; })) ++size;
    PlacementPoints points;
    points.phaseBonus = 12 - 2 * s.phase;
    points.region = size * (size + 1) / 2 + points.phaseBonus;
    p.score += points.region;
    int c = colorIndex(color);
    if (s.bonusClaims[c] >= 2) return points;
    for (CellMask mask = boardIndex(p.map).colors[c]; mask; mask &= mask - 1)
        if (!p.estate[firstCell(mask)]) return points;
    int place = ++s.bonusClaims[c];
    p.bonuses[c] = place;
    points.colorBonus = static_cast<int>(s.players.size()) + (place == 1 ? 3 : 0);
    p.score += points.colorBonus;
    return points;
}

void buildingEffect(PublicState& s, Player& p, int kind) {
    switch (kind) {
        case Warehouse: s.effect = Effect::Warehouse; break;
        case Carpenter: s.effect = Effect::Workshop; break;
        case Church: s.effect = Effect::Church; break;
        case Market: s.effect = Effect::Market; break;
        case BoardingHouse: p.workers += 4; break;
        case Bank: p.silver += 2; break;
        case CityHall: s.effect = Effect::CityHall; break;
        case Watchtower: p.score += 4; break;
        case WhiteCastle: s.effect = Effect::WhiteCastle; break;
        case Crane: s.effect = Effect::Crane; break;
    }
}

PlacementPoints placeTile(PublicState& s, Player& p, const Action& a) {
    Tile tile = p.storage[a.tile];
    p.storage.erase(p.storage.begin() + a.tile);
    p.estate[a.cell] = tile;
    auto points = scoreRegion(s, p, board(p.map)[a.cell].color, a.cell);
    switch (tile.color) {
        case Color::Castle: s.effect = Effect::Castle; break;
        case Color::Knowledge: p.knowledge[tile.kind] = true; break;
        case Color::Ship:
            ++p.ships;
            p.trackTie = ++s.trackClock;
            s.effect = Effect::Ship;
            break;
        case Color::Pasture: {
            std::array<int, Geese + 1> herds{};
            for (int i : regions(p.map)[a.cell]) {
                const auto& herd = p.estate[i];
                if (herd && herd->color == Color::Pasture)
                    herds[herd->kind] += herd->count + int(p.knowledge[7]);
            }
            // Choosing a species for geese has no effect beyond this score.
            p.score += herds[Geese] + (tile.kind == Geese ?
                *std::max_element(herds.begin(), herds.begin() + Geese) : herds[tile.kind]);
            break;
        }
        case Color::Inn:
        case Color::Mine: break;
        case Color::Building: buildingEffect(s, p, tile.kind); break;
    }
    return points;
}

} // namespace

bool Purchases::available(const PublicState& s) const {
    if (silver && !s.depots[6].empty()) return true;
    if (numbered())
        for (int d = 0; d < 6; ++d)
            for (const auto& tile : s.depots[d])
                if (allows(d, tile)) return true;
    return false;
}

bool canPlaceTile(const Player& p, const Tile& tile, int cell) {
    if (p.estate[cell] || (tile.color != Color::Inn && board(p.map)[cell].color != tile.color)) return false;
    const auto& adjacent = neighbors()[cell];
    if (std::none_of(adjacent.begin(), adjacent.end(), [&](int i){ return p.estate[i].has_value(); }))
        return false;
    if (tile.color == Color::Inn || (tile.color == Color::Building && !p.knowledge[1])) {
        for (int i : regions(p.map)[cell])
            if (p.estate[i] && p.estate[i]->color == tile.color && p.estate[i]->kind == tile.kind) return false;
    }
    return true;
}

int placementWorkerCost(const Player& p, int die, int cell) {
    return die == -1 ? 0 : placementRollCost(p, p.dice[die], cell);
}

int placementRollCost(const Player& p, int roll, int cell) {
    const Cell& site = board(p.map)[cell];
    return rollCost(p, roll, site.die, freePlacementStep(p, site.color));
}

int saleWorkerCost(const Player& p, int die, int good) {
    return workerCost(p, die, good + 1, false);
}

int depotWorkerCost(const Player& p, int die, int depot) {
    return workerCost(p, die, depot + 1, p.knowledge[12]);
}

const std::array<std::vector<int>,37>& neighbors() {
    static const auto result = [] {
        std::array<std::vector<int>,37> edges;
        const auto& cells = board();
        for (int i = 0; i < 37; ++i) {
            for (int j = 0; j < 37; ++j) {
                int q = cells[i].q - cells[j].q, r = cells[i].r - cells[j].r;
                if (std::max({std::abs(q), std::abs(r), std::abs(q + r)}) == 1)
                    edges[i].push_back(j);
            }
        }
        return edges;
    }();
    return result;
}

const std::array<std::vector<int>,37>& regions(int map) {
    static const auto maps = [] {
        std::array<std::array<std::vector<int>,37>,boardCount> result;
        for (int id = 1; id <= boardCount; ++id) {
            auto& components = result[id - 1];
            const auto& cells = board(id);
            for (int i = 0; i < 37; ++i) {
                if (!components[i].empty()) continue;
                std::vector<int> group{i};
                for (std::size_t k = 0; k < group.size(); ++k) {
                    for (int adj : neighbors()[group[k]]) {
                        if (cells[adj].color == cells[i].color &&
                            std::find(group.begin(), group.end(), adj) == group.end()) group.push_back(adj);
                    }
                }
                for (int member : group) components[member] = group;
            }
        }
        return result;
    }();
    return maps.at(map - 1);
}

const BoardIndex& boardIndex(int map) {
    static const auto maps = [] {
        std::array<BoardIndex, boardCount> result{};
        for (int id = 1; id <= boardCount; ++id) {
            auto& index = result[id - 1];
            const auto& cells = board(id);
            const auto& groups = regions(id);
            for (int i = 0; i < 37; ++i) {
                index.colors[static_cast<int>(cells[i].color)] |= cellBit(i);
                index.terrain[i] = cells[i].color;
                ++index.colorSize[static_cast<int>(cells[i].color)];
                for (int n : neighbors()[i]) index.adjacent[i] |= cellBit(n);
                index.head[i] = groups[i].front();
                index.size[i] = static_cast<int>(groups[i].size());
            }
            for (int i = 0; i < 37; ++i) {
                if (index.head[i] != i) continue;
                BoardIndex::Region region{i, cells[i].color, {}};
                CellMask reached = 0;
                for (int n : groups[i]) reached |= cellBit(n);
                for (int n : groups[i]) index.region[n] = reached;
                for (CellMask& layer : region.within) {
                    for (CellMask mask = reached; mask; mask &= mask - 1)
                        reached |= index.adjacent[firstCell(mask)];
                    layer = reached;
                }
                index.groups.push_back(region);
            }
        }
        return result;
    }();
    return maps.at(map - 1);
}

std::vector<int> trackOrder(const PublicState& s) {
    std::vector<int> result;
    fillTrackOrder(s, result);
    return result;
}

State newGame(int count, std::uint32_t seed, const std::vector<int>& maps,
              const std::vector<int>& castles, int expansions) {
    if (count < 2 || count > 4) throw std::invalid_argument("player count must be 2 to 4");
    if ((!maps.empty() && static_cast<int>(maps.size()) != count) ||
        (!castles.empty() && static_cast<int>(castles.size()) != count))
        throw std::invalid_argument("expected one map and starting castle per seat");
    State s;
    s.rng.seed(seed);
    s.players.resize(count);
    s.expansions = expansions;
    s.bags = supply(expansions);
    for (auto& bag : s.bags) shuffle(bag, s.rng);
    for (int g = 0; g < 6; ++g)
        for (int n = 0; n < goodsPerType; ++n) s.goodsBag.push_back(g);
    shuffle(s.goodsBag, s.rng);
    int first = below(s.rng, count);
    for (int pos = 0; pos < count; ++pos) {
        int seat = (first + pos) % count;
        Player& p = s.players[seat];
        p.map = maps.empty() ? 1 : maps[seat];
        const auto& cells = board(p.map);
        int start = castles.empty() ? -1 : castles[seat];
        if (start == -2 && count == 2) start = expertCastleStarts(p.map)[pos];
        if (start == -1) {
            if (p.map == 1) {
                auto center = std::find_if(cells.begin(), cells.end(), [](const Cell& c){ return !c.q && !c.r; });
                start = static_cast<int>(center - cells.begin());
            } else {
                std::vector<int> options;
                for (int i = 0; i < 37; ++i)
                    if (cells[i].color == Color::Castle) options.push_back(i);
                start = options.at(below(s.rng, options.size()));
            }
        }
        if (start < 0 || start >= 37 || cells[start].color != Color::Castle)
            throw std::invalid_argument("starting castle must occupy a dark green hex on this estate");
        p.workers = pos + 1;
        p.trackTie = count - pos;
        p.estate[start] = draw(s.bags[colorIndex(Color::Castle)]);
        for (int i = 0; i < 3; ++i) ++p.goods[draw(s.goodsBag)];
    }
    s.trackClock = count;
    beginRound(s);
    revealRound(s);
    return s;
}

std::vector<Action> legalActions(const PublicState& s) {
    std::vector<Action> out;
    legalActions(s, out);
    return out;
}

void legalActions(const PublicState& s, std::vector<Action>& out) {
    if (s.finished) { out.clear(); return; }
    const auto& p = s.players[s.active];
    PlacementIndex sites(boardIndex(p.map));
    if (!p.storage.empty() && (s.effect == Effect::None || s.effect == Effect::Castle ||
        s.effect == Effect::WhiteCastle || s.effect == Effect::CityHall)) {
        for (int i = 0; i < 37; ++i)
            if (p.estate[i]) sites.add(i, *p.estate[i]);
    }
    legalActions(s, out, sites);
}

void legalActions(const PublicState& s, std::vector<Action>& out, const PlacementIndex& sites) {
    out.clear();
    if (s.finished) return;
    const auto& p = s.players[s.active];
    switch (s.effect) {
        case Effect::Castle: regularOptions(s, -1, out, sites); return;
        case Effect::WhiteCastle:
            regularOptions(s, -1, out, sites);
            for (auto& a : out) {
                if (a.kind == Kind::Take) a.workers = rollCost(p, s.whiteDie, a.depot + 1, p.knowledge[12]);
                if (a.kind == Kind::Sell) a.workers = rollCost(p, s.whiteDie, a.good + 1, false);
                if (a.kind == Kind::Place) a.workers = placementRollCost(p, s.whiteDie, a.cell);
            }
            out.erase(std::remove_if(out.begin(), out.end(), [&](const Action& a){
                return a.workers > p.workers;
            }), out.end());
            if (canHire(p)) out.push_back(Action{Kind::Hire});
            return;
        case Effect::Crane:
            for (int kind = Warehouse; kind <= ((s.expansions & WhiteCastles) ? WhiteCastle : Watchtower); ++kind)
                out.push_back(Action{Kind::Copy, -1, -1, kind});
            break;
        case Effect::Ship: shippingOptions(s, out); return;
        case Effect::CityHall: placementOptions(p, -1, out, sites); break;
        case Effect::Warehouse: saleOptions(p, -1, out); break;
        case Effect::Workshop:
        case Effect::Market:
        case Effect::Church: takeOptions(s, -1, out); break;
        case Effect::None: {
            for (int die = 0; die < 2; ++die)
                if (!p.used[die]) regularOptions(s, die, out, sites);
            const Purchases purchases(s, s.active);
            takeOptions(s, -1, out, &purchases);
            if (canHire(p)) out.push_back(Action{Kind::Hire});
            if (p.used[0] && p.used[1]) out.push_back(Action{Kind::End});
            return;
        }
    }
    out.push_back(Action{Kind::Skip});
}

static void spendDie(PublicState& s, const Action& a) {
    Player& p = s.players[s.active];
    if (a.die >= 0) p.used[a.die] = true;
    p.workers -= a.workers;
    s.effect = Effect::None;
}

void receiveTile(PublicState& s, const Action& a, const Tile& tile) {
    spendDie(s, a);
    auto& p = s.players[s.active];
    if (a.discard >= 0) p.storage[a.discard] = tile;
    else p.storage.push_back(tile);
    if (a.kind == Kind::Buy) {
        if (a.workers) s.usedKnowledge6 = true;
        else { p.silver -= 2; s.bought = true; }
    }
}

PlacementPoints applyActionEffects(PublicState& s, const Action& a) {
    if (a.kind == Kind::End) return {};
    if (a.kind == Kind::Hire) {
        auto& p = s.players[s.active];
        --p.silver;
        p.workers += 2;
        return {}; // still owes the white-die action, if any
    }
    if (a.kind == Kind::Take || a.kind == Kind::Buy) {
        auto& depot = s.depots[a.depot];
        receiveTile(s, a, depot[a.tile]);
        depot.erase(depot.begin() + a.tile);
        return {};
    }
    spendDie(s, a);
    Player& p = s.players[s.active];
    switch (a.kind) {
        case Kind::Copy: buildingEffect(s, p, a.tile); break;
        case Kind::Hire: break;
        case Kind::Take:
        case Kind::Buy: break; // handled above
        case Kind::Place: return placeTile(s, p, a);
        case Kind::Sell:
            p.score += p.goods[a.good] * static_cast<int>(s.players.size());
            p.sold[a.good] += p.goods[a.good];
            p.goods[a.good] = 0;
            p.silver += 1 + int(p.knowledge[3]);
            p.workers += int(p.knowledge[4]);
            break;
        case Kind::Workers:
            p.workers += p.knowledge[14] ? 4 : 2;
            p.silver += int(p.knowledge[13]);
            break;
        case Kind::Collect:
            for (int d : {a.depot, a.depot2}) {
                if (d < 0) continue;
                for (int g = 0; g < 6; ++g) {
                    if (!(a.mask & (1 << g))) continue;
                    p.goods[g] += s.depotGoods[d][g];
                    s.depotGoods[d][g] = 0;
                }
            }
            break;
        case Kind::Skip: break;
        case Kind::End: break;
    }
    return {};
}

bool applyBeforeReveal(PublicState& s, const Action& a, ActionReport* report) {
    const auto& p = s.players[s.active];
    if (report) *report = {{}, -p.score, -p.silver, -p.workers, -p.ships};
    const auto points = applyActionEffects(s, a);
    if (report) {
        report->points = points;
        report->score += p.score;
        report->silver += p.silver;
        report->workers += p.workers;
        report->ships += p.ships;
    }
    if (a.kind == Kind::End) return endTurn(s);
    if (s.effect != Effect::None || !p.used[0] || !p.used[1] ||
        Purchases(s, s.active).available(s) || canHire(p)) return false;
    return endTurn(s);
}

void revealRound(State& s) {
    if (s.round == 1) preparePhase(s);
    for (auto& p : s.players)
        for (int& die : p.dice) die = 1 + below(s.rng, 6);
    s.whiteDie = 1 + below(s.rng, 6);
    ++s.depotGoods[s.whiteDie - 1][s.phaseGoods[s.round - 1]];
}

void apply(State& s, const Action& a, ActionReport* report) {
    if (applyBeforeReveal(s, a, report)) revealRound(s);
}

FinalPoints endPoints(const Player& p, KnowledgeScores* scores) {
    BuildingCounts buildings{};
    std::array<bool,Geese + 1> animals{};
    for (const auto& tile : p.estate) {
        if (!tile) continue;
        if (tile->color == Color::Pasture) animals[tile->kind] = true;
        if (tile->color == Color::Building) ++buildings[tile->kind];
    }
    return endPoints(p, buildings, std::count(animals.begin(), animals.end(), true), scores);
}

FinalPoints endPoints(const Player& p, const BuildingCounts& buildings, int animalTypes, KnowledgeScores* scores) {
    FinalPoints points;
    if (scores) scores->fill(0);
    const auto award = [&](int number, int amount) {
        if (scores) (*scores)[number] = amount;
        points.knowledge += amount;
    };
    points.silver = p.silver;
    points.workers = p.workers / 2;
    points.goods = std::accumulate(p.goods.begin(), p.goods.end(), 0);
    if (p.knowledge[15]) award(15, 3 * countTypes(p.sold));
    // A crane scores once. Attribute it to the first eligible knowledge tile
    // so that the per-tile breakdown always adds up to the engine total.
    int cranes = buildings[Crane];
    const auto scoreBuildings = [&](int k) {
        if (!p.knowledge[k]) return;
        award(k, 4 * (buildings[scoringBuilding(k)] + cranes));
        cranes = 0;
    };
    for (int k = 16; k <= 23; ++k) scoreBuildings(k);
    scoreBuildings(29);
    if (p.knowledge[24]) award(24, 4 * animalTypes);
    if (p.knowledge[25]) award(25, std::accumulate(p.sold.begin(), p.sold.end(), 0));
    if (p.knowledge[26]) award(26, 2 * countTypes(p.bonuses));
    return points;
}

std::vector<int> ranking(const PublicState& s) {
    // The German original awards ties to the duchy with MORE empty spaces.
    auto order = trackOrder(s);
    std::reverse(order.begin(), order.end());
    std::stable_sort(order.begin(), order.end(), [&](int a, int b){
        const auto& p = s.players[a];
        const auto& q = s.players[b];
        if (p.score != q.score) return p.score > q.score;
        return countOccupied(p) < countOccupied(q);
    });
    return order;
}

std::string actionLabel(const State& s, const Action& a) {
    const auto& p = s.players[s.active];
    const auto depotName = [](int d) { return d == 6 ? std::string("黑市") : std::to_string(d + 1) + " 号仓"; };
    std::string label;
    switch (a.kind) {
        case Kind::Copy: label = "起重机 · 使用" + tileName({Color::Building, a.tile}) + "效果"; break;
        case Kind::Hire: label = "花 1 银币换取 2 名工人"; break;
        case Kind::Buy:
        case Kind::Take:
            label = a.kind == Kind::Take ? "领取" : a.workers ? "花 2 名工人购买" : "花 2 银币购买";
            label += tileName(s.depots[a.depot][a.tile]) + "（" + depotName(a.depot) + "）";
            if (a.discard >= 0) label += "，替换" + std::string(tileName(p.storage[a.discard]));
            break;
        case Kind::Place:
            label = "建造" + std::string(tileName(p.storage[a.tile])) + "（地块 "
                    + std::to_string(a.cell + 1) + " · " + std::to_string(board(p.map)[a.cell].die) + " 点）";
            break;
        case Kind::Sell:
            label = "出售 " + std::to_string(a.good + 1) + " 号货物 ×" + std::to_string(p.goods[a.good]); break;
        case Kind::Workers:
            label = std::string("招募 ") + (p.knowledge[14] ? "4" : "2") + " 名工人";
            if (p.knowledge[13]) label += "，获得 1 银币";
            break;
        case Kind::Collect: {
            if (!a.mask) return "空船返航";
            for (int depot : {a.depot, a.depot2}) {
                if (depot < 0) continue;
                std::string cargo;
                for (int good = 0; good < 6; ++good) {
                    int count = s.depotGoods[depot][good];
                    if (count && (a.mask & (1 << good)))
                        cargo += " " + std::to_string(good + 1) + "号×" + std::to_string(count);
                }
                if (!cargo.empty()) label += (label.empty() ? "从" : "，从") + depotName(depot) + "装载" + cargo;
            }
            break;
        }
        case Kind::Skip: label = "放弃本次建筑奖励"; break;
        case Kind::End: label = "结束回合"; break;
    }
    if (a.die >= 0) label += " · 骰 " + std::to_string(p.dice[a.die]);
    if (s.effect == Effect::WhiteCastle && a.kind != Kind::Hire)
        label += " · 白骰 " + std::to_string(s.whiteDie);
    if (a.workers && a.kind != Kind::Buy) label += " · " + std::to_string(a.workers) + " 工人";
    return label;
}
} // namespace burgundy
