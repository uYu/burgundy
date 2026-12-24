#include "value_model.hpp"
#include "game.hpp"

#include <algorithm>
#include <numeric>

namespace burgundy {
namespace {

enum Feature {
    FutureRounds, RoundsUntilIncome, DiceLeft, ActiveTurn, FirstNextRound, PurchaseAvailable,
    WorkersHeld, SilverHeld, GoodsHeld, GoodsTypes, LargestShipment, TypesSold, EarnedScore,
    EstateSize, FutureMineIncome, BestShipLoad, FrontierDieFaces, OneTileRegionPoints,
    ColorBonusesInReach, ReserveSize, ReadyReserves, AffordableReserves, FreeReserves,
    BestReserveCompletion, BestReserveHerd, MarketFits, MarketAffordable, TakeAndBuild,
    BestMarketCompletion, BestMarketHerd, RemainingDieAdjustments, ScoringKnowledgePoints,
    BuiltColor, OpenColor = BuiltColor + 6, ReserveColor = OpenColor + 6,
    Knowledge = ReserveColor + 6, PendingEffect = Knowledge + 26,
    ReserveBuilding = PendingEffect + 7, ReserveKnowledge = ReserveBuilding + 8,
    FeatureCount = ReserveKnowledge + 26
};
static_assert(FeatureCount == std::tuple_size<ValueFeatures>::value);

constexpr int buildingSites = 6;
constexpr int innSites = buildingSites + Crane;
int siteType(const Tile& t) {
    if (t.color == Color::Inn) return innSites;
    if (t.color == Color::Building) return buildingSites + t.kind - 1;
    return static_cast<int>(t.color);
}

// Availability depends on the building's kind in cities. For the other
// terrains we can share one geometry lookup per color across every offer.
struct Sites {
    bool open = false;
    std::array<int, 2> minCost{1000, 1000};
    int bestCompletion = 0;
    std::array<int, Geese + 1> herd{};
};

int animalGain(const Tile& t, const Sites& sites, const Player& player) {
    if (t.color != Color::Pasture) return 0;
    return sites.herd[t.kind] + t.count + int(player.knowledge[7]);
}

} // namespace

double securedPoints(const State& state, int seat) {
    const Player& p = state.players.at(seat);
    return state.finished ? p.score : p.score + endPoints(p).total();
}

ValueFeatures valueFeatures(const State& s, int seat) {
    ValueFeatures f{};
    const Player& p = s.players.at(seat);
    const auto& cells = board(p.map);
    const auto& index = boardIndex(p.map);
    PlacementIndex sitesIndex(index);
    BuildingCounts buildings{};
    int species = 0;
    const int roundsLeft = 5 * (5 - s.phase) + 5 - s.round;
    const bool turnLeft = !s.finished &&
        std::find(s.order.begin() + s.turnIndex, s.order.end(), seat) != s.order.end();
    const bool active = !s.finished && s.active == seat;
    const std::array<bool, 2> die{turnLeft && !p.used[0], turnLeft && !p.used[1]};
    const Purchases purchases(s, seat);
    const bool bonusPlace = active && (s.effect == Effect::Castle || s.effect == Effect::CityHall);

    f[FutureRounds] = roundsLeft / 24.f;
    f[RoundsUntilIncome] = (5 - s.round) / 4.f;
    f[DiceLeft] = (int(die[0]) + int(die[1])) / 2.f;
    f[ActiveTurn] = active;
    f[FirstNextRound] = trackOrder(s).front() == seat;
    f[PurchaseAvailable] = turnLeft && purchases.available(s);
    f[WorkersHeld] = p.workers / 6.f;
    f[SilverHeld] = p.silver / 6.f;
    f[GoodsHeld] = std::accumulate(p.goods.begin(), p.goods.end(), 0) / 10.f;
    f[GoodsTypes] = std::count_if(p.goods.begin(), p.goods.end(), [](int n) { return n > 0; }) / 3.f;
    f[LargestShipment] = *std::max_element(p.goods.begin(), p.goods.end()) / 5.f;
    f[TypesSold] = std::count_if(p.sold.begin(), p.sold.end(), [](int n) { return n > 0; }) / 6.f;
    f[EarnedScore] = p.score / 200.f;
    f[RemainingDieAdjustments] = p.workers * (p.knowledge[8] ? 2 : 1) / 10.f;
    if (active && s.effect != Effect::None && s.effect <= Effect::Ship)
        f[PendingEffect + static_cast<int>(s.effect) - 1] = 1.f;
    for (int id = 1; id <= 26; ++id) f[Knowledge + id - 1] = p.knowledge[id];

    std::array<int, 37> filled{};
    std::array<int, 6> missing{};
    std::array<std::array<int, Geese + 1>, 37> herds{};
    for (int i = 0; i < 37; ++i) {
        if (!p.estate[i]) {
            ++missing[static_cast<int>(cells[i].color)];
            continue;
        }
        const Tile& t = *p.estate[i];
        f[EstateSize] += 1.f / 37;
        f[BuiltColor + static_cast<int>(cells[i].color)] += 0.125f;
        sitesIndex.add(i, t);
        const int group = index.head[i];
        ++filled[group];
        if (t.color == Color::Building) ++buildings[t.kind];
        if (t.color == Color::Pasture) {
            herds[group][t.kind] += t.count + int(p.knowledge[7]);
            species |= 1 << t.kind;
        }
        if (t.color == Color::Mine) f[FutureMineIncome] += (6 - s.phase) / 10.f;
    }

    f[ScoringKnowledgePoints] = endPoints(p, buildings, __builtin_popcount(species)).knowledge / 25.f;

    std::array<Sites, innSites + 1> sites{};
    std::array<bool, 6> faces{};
    // The placement mask visits only empty frontier cells, in board order.
    for (CellMask mask = sitesIndex.open; mask; mask &= mask - 1) {
        const int i = firstCell(mask);
        const Color color = cells[i].color;
        const int c = static_cast<int>(color);
        f[OpenColor + c] += 0.125f;
        faces[cells[i].die - 1] = true;
        const int group = index.head[i];
        const int size = index.size[i];
        const bool hasInn = sitesIndex.innRegions & cellBit(i);
        const int printed = size + (hasInn && size < 8);
        const int completion = size == filled[group] + 1 ? printed * (printed + 1) / 2 + 12 - 2 * s.phase : 0;
        f[OneTileRegionPoints] += completion / 50.f;
        if (missing[c] == 1 && s.bonusClaims[c] < 2) f[ColorBonusesInReach] += 0.5f;
        const int begin = color == Color::Building ? 1 : 0;
        const int end = color == Color::Building ? (s.expansions ? Crane : Watchtower) : 0;
        const int cost0 = die[0] ? placementWorkerCost(p, 0, i) : 1000;
        const int cost1 = die[1] ? placementWorkerCost(p, 1, i) : 1000;
        if ((s.expansions & Inns) && !hasInn) {
            auto& option = sites[innSites];
            option.open = true;
            option.minCost[0] = std::min(option.minCost[0], cost0);
            option.minCost[1] = std::min(option.minCost[1], cost1);
            option.bestCompletion = std::max(option.bestCompletion,
                completion + (completion && size < 8 ? size + 1 : 0));
        }
        for (int kind = begin; kind <= end; ++kind) {
            const Tile t{color, kind};
            if (color == Color::Building && !(sitesIndex.allowed(p, t) & cellBit(i))) continue;
            Sites& option = sites[siteType(t)];
            option.open = true;
            option.minCost[0] = std::min(option.minCost[0], cost0);
            option.minCost[1] = std::min(option.minCost[1], cost1);
            option.bestCompletion = std::max(option.bestCompletion, completion);
            if (color == Color::Pasture) {
                for (int species = 1; species < Geese; ++species) {
                    option.herd[species] = std::max(option.herd[species], herds[group][species] + herds[group][Geese]);
                    option.herd[Geese] = std::max(option.herd[Geese], herds[group][species]);
                }
            }
        }
    }
    f[FrontierDieFaces] = std::count(faces.begin(), faces.end(), true) / 6.f;

    f[ReserveSize] = p.storage.size() / 3.f;
    for (const Tile& t : p.storage) {
        if (t.color != Color::Inn) f[ReserveColor + static_cast<int>(t.color)] += 1.f / 3;
        if (t.color == Color::Building && t.kind <= Watchtower) f[ReserveBuilding + t.kind - 1] += 1.f / 3;
        if (t.color == Color::Knowledge && t.kind <= 26) f[ReserveKnowledge + t.kind - 1] += 1.f / 3;
        const Sites& option = sites[siteType(t)];
        if (!option.open) continue;
        f[ReadyReserves] += 1.f / 3;
        const int cost = bonusPlace ? 0 : std::min(option.minCost[0], option.minCost[1]);
        if (cost <= p.workers) f[AffordableReserves] += 1.f / 3;
        if (cost == 0) f[FreeReserves] += 1.f / 3;
        f[BestReserveCompletion] = std::max(f[BestReserveCompletion], option.bestCompletion / 20.f);
        f[BestReserveHerd] = std::max(f[BestReserveHerd], animalGain(t, option, p) / 10.f);
    }

    for (int depot = 0; depot < 7; ++depot) {
        std::array<int, 2> takeCost{1000, 1000};
        for (int d = 0; d < 2; ++d) {
            if (depot < 6 && die[d]) takeCost[d] = depotWorkerCost(p, d, depot);
        }
        bool sawInn = false;
        for (const Tile& t : s.depots[depot]) {
            if (t.color == Color::Inn && sawInn) continue;
            sawInn = t.color == Color::Inn;
            const Sites& option = sites[siteType(t)];
            if (!option.open) continue;
            f[MarketFits] += 1.f / 16;
            const bool buy = turnLeft && purchases.allows(depot, t);
            if (buy || std::min(takeCost[0], takeCost[1]) <= p.workers) f[MarketAffordable] += 1.f / 16;
            int cost = std::min(takeCost[0] + option.minCost[1], takeCost[1] + option.minCost[0]);
            if (buy) cost = std::min(cost, purchases.workerCost(depot) + std::min(option.minCost[0], option.minCost[1]));
            if (cost <= p.workers) f[TakeAndBuild] += 1.f / 16;
            // Long-term potential from the visible supply. MarketAffordable
            // and TakeAndBuild separately encode this roll's worker costs.
            f[BestMarketCompletion] = std::max(f[BestMarketCompletion], option.bestCompletion / 20.f);
            f[BestMarketHerd] = std::max(f[BestMarketHerd], animalGain(t, option, p) / 10.f);
        }
    }
    // A ship can load matching goods plus as many new types as will fit.
    const int slots = 3 - std::count_if(p.goods.begin(), p.goods.end(), [](int n) { return n > 0; });
    for (int depot = 0; depot < 6; ++depot) {
        int count = 0;
        std::array<int, 6> newGoods{};
        for (int type = 0; type < 6; ++type) {
            int n = s.depotGoods[depot][type];
            if (p.knowledge[5]) n += s.depotGoods[(depot + 1) % 6][type];
            if (p.goods[type]) count += n;
            else newGoods[type] = n;
        }
        std::sort(newGoods.rbegin(), newGoods.rend());
        count = std::accumulate(newGoods.begin(), newGoods.begin() + slots, count);
        f[BestShipLoad] = std::max(f[BestShipLoad], count / 6.f);
    }
    return f;
}

} // namespace burgundy
