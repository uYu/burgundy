// Model inputs for one candidate. Only deterministic effects of public information.
#pragma once
#include "graph-plans.hpp"
#include <algorithm>
#include <numeric>

namespace burgundy {
struct ActionFeatures {
    int score, region, colorBonus, pasture, herdTiles, emptyInRegion;
    int silver, workers, goods, knowledgePoints;
    int possibleSites = 0, bestSiteScore = 0;
    int hallOptions = 0, bestHallScore = 0;

    std::array<int,14> values() const {
        return {score, region, colorBonus, pasture, herdTiles, emptyInRegion, silver, workers,
                goods, knowledgePoints, possibleSites, bestSiteScore, hallOptions, bestHallScore};
    }
};

inline ActionFeatures actionFeatures(const State& s, const Action& a, int knowledgeBefore,
                                     PlanFeatures* plan = nullptr) {
    State next = s;
    auto points = applyActionEffects(next, a);
    const auto& p = s.players[s.active];
    const auto& q = next.players[s.active];
    ActionFeatures f{};
    f.score = q.score - p.score;
    f.region = points.region;
    f.colorBonus = points.colorBonus;
    f.silver = q.silver - p.silver;
    f.workers = q.workers - p.workers;
    f.goods = std::accumulate(q.goods.begin(), q.goods.end(), 0)
           - std::accumulate(p.goods.begin(), p.goods.end(), 0);
    f.knowledgePoints = endPoints(q).knowledge - knowledgeBefore;
    if (a.kind == Kind::Place) {
        const auto tile = p.storage[a.tile];
        if (plan) *plan=placementPlan(s,next,tile);
        for (int site : regions(p.map)[a.cell]) {
            const auto& neighbor = q.estate[site];
            f.emptyInRegion += !neighbor;
            if (tile.color == Color::Pasture && neighbor && tile.kind == neighbor->kind) ++f.herdTiles;
        }
        if (tile.color == Color::Pasture) f.pasture = f.score - f.region - f.colorBonus;
    }

    const bool take = a.kind == Kind::Take || a.kind == Kind::Buy;
    const bool hall = a.kind == Kind::Place && next.effect == Effect::CityHall;
    if (!take && !hall) return f;
    // Take: geometric opportunities for the acquired face, ignoring future dice.
    // City hall: the same placements really are free now. Count duplicate faces once.
    int acquired = a.discard < 0 ? int(q.storage.size()) - 1 : a.discard;
    for (int t = 0; t < int(q.storage.size()); ++t) {
        if (take && t != acquired) continue;
        const Tile tile = q.storage[t];
        if (hall && std::any_of(q.storage.begin(), q.storage.begin() + t, [&](const Tile& x){
            return x.color == tile.color && x.kind == tile.kind && x.count == tile.count;
        })) continue;
        for (int site = 0; site < 37; ++site) {
            if (!canPlaceTile(q, tile, site)) continue;
            Action place;
            place.kind = Kind::Place; place.tile = t; place.cell = site;
            State after = next;
            applyActionEffects(after, place);
            int gain = after.players[s.active].score - q.score;
            if (take && plan && (tile.color==Color::Knowledge || tile.color==Color::Building)) {
                auto candidate=placementPlan(next,after,tile);
                for (size_t j=0;j<plan->size();++j) (*plan)[j]=std::max((*plan)[j],candidate[j]);
            }
            if (hall) {
                ++f.hallOptions;
                f.bestHallScore = std::max(f.bestHallScore, gain);
            } else {
                ++f.possibleSites;
                f.bestSiteScore = std::max(f.bestSiteScore, gain);
            }
        }
    }
    return f;
}
}
