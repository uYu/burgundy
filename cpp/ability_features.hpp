#pragma once
#include "game.hpp"

#include <algorithm>
#include <array>
#include <numeric>

namespace burgundy::abilities {

// Only the rules adapter knows printed tile numbers. The estimator receives
// quantities for effects and their public opportunities, never target IDs.
enum class Rule {
    Sell, Take, Workers, Silver, Place, Points,
    Duplicate, PerMine, SaleSilver, SaleWorkers, ExtraDepot, BuyFromDepot,
    Herd, PipPerWorker, DiscountPlace, DiscountTake, RecruitSilver, RecruitWorkers,
    SoldTypes, Buildings, Species, SoldUnits, Bonuses, RulesOnly
};

struct Ability {
    Rule rule;
    int amount = 1; // incremental units relative to the ordinary action
    int target = 0; // terrain mask or building matched for scoring
};

constexpr int terrain(Color color) { return 1 << static_cast<int>(color); }

inline Ability describe(const Tile& t) {
    using R = Rule;
    constexpr int structures = terrain(Color::Building);
    constexpr int land = terrain(Color::Castle) | terrain(Color::Mine) | terrain(Color::Knowledge);
    constexpr int transport = terrain(Color::Ship) | terrain(Color::Pasture);
    constexpr std::array<Ability, 8> buildings{{
        {R::Sell}, {R::Take, 1, structures}, {R::Take, 1, land}, {R::Take, 1, transport},
        {R::Workers, 4}, {R::Silver, 2}, {R::Place}, {R::Points, 4}
    }};
    // B has no learned columns for a selectable building, an extra
    // white die, a tie on the bridge, or a silver-for-workers exchange.
    // Evaluate those through legal rollouts and the planning heuristic.
    if (t.color == Color::Building && t.kind > Watchtower) return {R::RulesOnly};
    if (t.color == Color::Building) return buildings.at(t.kind - 1);
    if (t.kind == 27 || t.kind == 28) return {R::RulesOnly};
    constexpr std::array<Ability, 15> ongoing{{
        {R::Duplicate}, {R::PerMine}, {R::SaleSilver}, {R::SaleWorkers}, {R::ExtraDepot},
        {R::BuyFromDepot}, {R::Herd}, {R::PipPerWorker}, {R::DiscountPlace, 1, structures},
        {R::DiscountPlace, 1, transport}, {R::DiscountPlace, 1, land}, {R::DiscountTake},
        {R::RecruitSilver}, {R::RecruitWorkers, 2}, {R::SoldTypes, 3}
    }};
    if (t.kind <= 15) return ongoing.at(t.kind - 1);
    if (int target = scoringBuilding(t.kind)) return {R::Buildings, 4, target};
    constexpr std::array<Ability, 3> scoring{{{R::Species, 4}, {R::SoldUnits}, {R::Bonuses, 2}}};
    return scoring.at(t.kind - 24);
}

// Owned knowledge contributes ongoing effects only. For unplaced tiles,
// distinguish the reserve from public offers. A market opportunity needs a
// legal site but ignores the future dice and the opponent's choices.
enum Field {
    RepeatSites, MineWorkers, SilverPerSale, WorkersPerSale, ExtraDepots, ExtraBuyOptions,
    HerdBonus, WorkerPips, DiscountedTargets, RecruitSilver, RecruitWorkers, ScoringRate,
    BankedPoints, ReservePoints, MarketPoints, OngoingCount,
    SaleActions = OngoingCount, SaleUnits, TakeActions, TakeOptions, ImmediateWorkers,
    ImmediateSilver, PurchaseUnlocked, PlaceActions, PlaceOptions, ImmediatePoints, Count
};
inline constexpr const char* names[] = {
    "repeat_sites", "mine_workers", "silver_per_sale", "workers_per_sale", "extra_depots",
    "extra_buy_options", "herd_bonus", "worker_pips", "discounted_targets", "recruit_silver",
    "recruit_workers", "scoring_rate", "banked_points", "reserve_points", "market_points",
    "free_sales", "sale_units", "free_takes", "take_options", "workers", "silver",
    "unlocks_buy", "free_placements", "placement_options", "points"
};
static_assert(std::size(names) == Count);
using Features = std::array<float, OngoingCount + 2 * Count>;

inline Features extract(const PublicState& s, int seat) {
    Features f{};
    const Player& p = s.players[seat];
    const auto& board = boardIndex(p.map);
    PlacementIndex sites(board);
    BuildingCounts built{}, stored{}, offered{};
    std::array<int, 6> missing = board.colorSize, numbered{}, stock{};
    std::array<bool, Geese + 1> animals{}, reserveSpecies{}, marketSpecies{};
    int mines = 0, repeat = 0, reserveOptions = 0, extraBuys = 0;
    for (int i = 0; i < 37; ++i) {
        if (!p.estate[i]) continue;
        const auto& t = *p.estate[i];
        sites.add(i, t);
        --missing[static_cast<int>(board.terrain[i])];
        if (t.color == Color::Building) ++built[t.kind];
        if (t.color == Color::Pasture) animals[t.kind] = true;
        if (t.color == Color::Mine) ++mines;
    }
    auto fits = [&](const Tile& t) { return (sites.open & sites.allowed(p, t)) != 0; };
    auto inspect = [&](const Tile& t, int depot) {
        const bool reserve = depot < 0;
        if (t.color == Color::Building) {
            auto mask = sites.open & board.colors[static_cast<int>(Color::Building)] & sites.blockedCities[t.kind];
            for (; mask; mask &= mask - 1) ++repeat;
        }
        if (!fits(t)) return;
        if (reserve) {
            ++reserveOptions;
            if (t.color != Color::Inn) ++stock[static_cast<int>(t.color)];
        } else if (depot != 6) {
            ++extraBuys;
            ++numbered[static_cast<int>(t.color)];
        }
        if (t.color == Color::Building) ++(reserve ? stored : offered)[t.kind];
        if (t.color == Color::Pasture && !animals[t.kind])
            (reserve ? reserveSpecies : marketSpecies)[t.kind] = true;
    };
    for (const auto& t : p.storage) inspect(t, -1);
    for (int d = 0; d < 7; ++d)
        for (const auto& t : s.depots[d]) inspect(t, d);

    auto types = [](const auto& a) { return int(std::count_if(a.begin(), a.end(), [](int n){ return n > 0; })); };
    auto sum = [](const auto& a) { return std::accumulate(a.begin(), a.end(), 0); };
    const int biggestSale = *std::max_element(p.goods.begin(), p.goods.end());
    int newSales = 0, saleTypes = 0, saleUnits = 0, nearColors = 0;
    for (int i = 0; i < 6; ++i) {
        newSales += p.goods[i] && !p.sold[i];
        int units = 0;
        for (const auto& depot : s.depotGoods) units += depot[i];
        saleTypes += units && !p.goods[i] && !p.sold[i];
        saleUnits += units;
        nearColors += missing[i] == 1 && s.bonusClaims[i] < 2;
    }
    auto targets = [](const auto& counts, int mask) {
        int n = 0;
        for (int c = 0; c < 6; ++c) if (mask & (1 << c)) n += counts[c];
        return n;
    };
    // The scoring channels share the same units across all target classes.
    // Opportunity counts are independent, not a promise that all can be taken.
    auto add = [&](const Tile& t, int source) {
        if (t.color != Color::Building && t.color != Color::Knowledge) return;
        if (source >= 0 && !fits(t)) return;
        float* dst = f.data() + (source == -2 ? 0 : source == -1 ? OngoingCount : OngoingCount + Count);
        const auto ability = describe(t);
        const int n = ability.amount, target = ability.target;
        auto score = [&](int now, int hand, int market) {
            dst[ScoringRate] += n;
            dst[BankedPoints] += n * now;
            dst[ReservePoints] += n * hand;
            dst[MarketPoints] += n * market;
        };
        using R = Rule;
        switch (ability.rule) {
        case R::RulesOnly: break;
        case R::Sell: dst[SaleActions] += n; dst[SaleUnits] += n * biggestSale; break;
        case R::Take:
            dst[TakeActions] += n;
            dst[TakeOptions] += targets(numbered, target) -
                (source >= 0 && source < 6 && (target & terrain(t.color)));
            break;
        case R::Workers: dst[ImmediateWorkers] += n; break;
        case R::Silver:
            dst[ImmediateSilver] += n;
            dst[PurchaseUnlocked] += source != 6 && p.silver < 2 && p.silver + n >= 2 &&
                (!s.depots[6].empty() || (p.knowledge[6] && extraBuys));
            break;
        case R::Place:
            dst[PlaceActions] += n;
            dst[PlaceOptions] += reserveOptions - (source == -1 && fits(t));
            break;
        case R::Points: dst[ImmediatePoints] += n; break;
        case R::Duplicate: dst[RepeatSites] += n * repeat; break;
        case R::PerMine: dst[MineWorkers] += n * mines * (6 - s.phase); break;
        case R::SaleSilver: dst[SilverPerSale] += n; break;
        case R::SaleWorkers: dst[WorkersPerSale] += n; break;
        case R::ExtraDepot: dst[ExtraDepots] += n; break;
        case R::BuyFromDepot: dst[ExtraBuyOptions] += n * (extraBuys - (source >= 0 && source < 6)); break;
        case R::Herd: dst[HerdBonus] += n; break;
        case R::PipPerWorker: dst[WorkerPips] += n; break;
        case R::DiscountPlace:
            dst[DiscountedTargets] += n * (targets(stock, target) + targets(numbered, target) -
                ((target & terrain(t.color)) && source != -2 && source < 6 && fits(t)));
            break;
        case R::DiscountTake: dst[DiscountedTargets] += n * (extraBuys - (source >= 0 && source < 6)); break;
        case R::RecruitSilver: dst[RecruitSilver] += n; break;
        case R::RecruitWorkers: dst[RecruitWorkers] += n; break;
        case R::SoldTypes: score(types(p.sold), newSales, saleTypes); break;
        case R::Buildings: score(built[target], stored[target], offered[target]); break;
        case R::Species: score(types(animals), types(reserveSpecies), types(marketSpecies)); break;
        case R::SoldUnits: score(sum(p.sold), sum(p.goods), saleUnits); break;
        case R::Bonuses: score(types(p.bonuses), 0, nearColors); break;
        }
    };
    for (int k = 1; k <= 29; ++k) if (p.knowledge[k]) add({Color::Knowledge, k}, -2);
    for (const auto& t : p.storage) add(t, -1);
    for (int d = 0; d < 7; ++d)
        for (const auto& t : s.depots[d]) add(t, d);
    return f;
}
} // namespace burgundy::abilities
