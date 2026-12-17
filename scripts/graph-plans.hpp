// Public, conditional opportunities once a candidate tile is actually on the estate.
#pragma once
#include "game.hpp"
#include <algorithm>
#include <numeric>
#include <set>
#include <stdexcept>

namespace burgundy {
inline int tileFace(const Tile& t) {
    switch (t.color) {
        case Color::Castle: return 1;
        case Color::Ship: return 2;
        case Color::Mine: return 3;
        case Color::Pasture: if (t.kind <= Chicken) return 4 + (t.kind-1)*3 + t.count-2; break;
        case Color::Building: if (t.kind <= Watchtower) return 16 + t.kind-1; break;
        case Color::Knowledge: if (t.kind <= 26) return 24 + t.kind-1; break;
        case Color::Inn: break;
    }
    throw std::invalid_argument("Graph training requires the original 49 tile faces");
}

enum PlanField {
    PayoutsLeft, NaturalDiceLeft, BankedKnowledge, ReserveTargets, MarketTargets,
    MineWorkerIncome, SaleStacks, SaleUnits, ExtraSilver, ExtraWorkers, ExtraCargo,
    ExtraBuyFaces, NewReserveSites, NewMarketSites, BestReserveHerdBonus, BestMarketHerdBonus,
    DiscountedRollTargets, SavedPipsInWorkers, NewlyAffordableNow, ColorsOneShort, ColorsTwoShort,
    BonusChoices, BestBonusScore, BestBonusKnowledge, BestBonusSilver, BestBonusWorkers,
    BuildableRewardFaces, BestRewardPlacementScore, ChainChoices, PurchaseUnlocked,
    TilePoints, TileSilver, TileWorkers, RewardFaces // 49 presence bits follow
};
using PlanFeatures = std::array<int,RewardFaces+49>;

inline int remainingDice(const State& s) {
    const auto& p = s.players[s.active];
    return 2*((5-s.phase)*5+5-s.round) + !p.used[0] + !p.used[1];
}

inline std::vector<Tile> uniqueTiles(const std::vector<Tile>& tiles) {
    std::array<bool,50> seen{};
    std::vector<Tile> out;
    for (auto t:tiles) if (!seen[tileFace(t)]) {
        seen[tileFace(t)]=true;
        out.push_back(t);
    }
    return out;
}

inline int bestLoad(State& s) {
    s.effect = Effect::Ship;
    int best = 0;
    for (const auto& move:legalActions(s)) {
        int count = 0;
        for (int d:{move.depot,move.depot2}) if (d>=0)
            for (int g=0; g<6; ++g) if (move.mask & (1<<g)) count+=s.depotGoods[d][g];
        best=std::max(best,count);
    }
    return best;
}

inline void rollDiscounts(const State& s, int id, PlanFeatures& f) {
    Player with=s.players[s.active], without=with;
    without.knowledge[id]=false;
    const auto dice=with.dice;
    // Fixed current targets across all six possible rolls, plus affordability on this roll.
    for (int roll=1; roll<=6; ++roll) {
        bool available=(!with.used[0] && dice[0]==roll) || (!with.used[1] && dice[1]==roll);
        with.dice[0]=without.dice[0]=roll;
        auto record=[&](int oldCost,int cost) {
            if (cost>=oldCost) return;
            ++f[DiscountedRollTargets];
            f[SavedPipsInWorkers]+=oldCost-cost;
            f[NewlyAffordableNow]+=available && cost<=with.workers && with.workers<oldCost;
        };
        for (int cell=0; cell<37; ++cell) {
            if (std::any_of(with.storage.begin(),with.storage.end(),[&](Tile t){return canPlaceTile(with,t,cell);}))
                record(placementWorkerCost(without,0,cell),placementWorkerCost(with,0,cell));
        }
        for (int d=0; d<6; ++d) {
            if (!s.depots[d].empty()) record(depotWorkerCost(without,0,d),depotWorkerCost(with,0,d));
            if (with.goods[d]) record(saleWorkerCost(without,0,d),saleWorkerCost(with,0,d));
        }
    }
}

inline bool purchaseOpen(const State& s) {
    const auto& p=s.players[s.active];
    if (p.silver<2 || s.bought) return false;
    if (!s.depots[6].empty()) return true;
    return p.knowledge[6] && std::any_of(s.depots.begin(),s.depots.begin()+6,[](const auto& d){return !d.empty();});
}

// Distinct placements, depots and sale types now affordable with the remaining dice.
inline int unlockedByWorkers(const State& state, int baselineWorkers) {
    State s=state;
    s.effect=Effect::None;
    const auto& p=s.players[s.active];
    std::set<std::array<int,3>> oldTargets, currentTargets;
    for (const auto& a:legalActions(s)) {
        if (a.die<0 || a.kind==Kind::Workers) continue;
        int face=0, target=a.good;
        if (a.kind==Kind::Place) { face=tileFace(p.storage[a.tile]); target=a.cell; }
        if (a.kind==Kind::Take) { face=tileFace(s.depots[a.depot][a.tile]); target=a.depot; }
        std::array<int,3> key{int(a.kind),face,target};
        currentTargets.insert(key);
        if (a.workers<=baselineWorkers) oldTargets.insert(key);
    }
    return int(currentTargets.size()-oldTargets.size());
}

inline void knowledgePlan(const State& s, int id, PlanFeatures& f) {
    const Player& p=s.players[s.active];
    Player without=p;
    without.knowledge[id]=false;
    f[BankedKnowledge]=endPoints(p).knowledge-endPoints(without).knowledge;
    if (id>=8 && id<=12) { rollDiscounts(s,id,f); return; }
    if (id==5) {
        State copy=s;
        int with=bestLoad(copy);
        copy.players[s.active].knowledge[5]=false;
        f[ExtraCargo]=with-bestLoad(copy);
        auto ships=[](const auto& tiles) {return std::count_if(tiles.begin(),tiles.end(),[](Tile t){return t.color==Color::Ship;});};
        f[ReserveTargets]=ships(p.storage);
        for (const auto& depot:s.depots) f[MarketTargets]+=ships(depot);
        return;
    }
    if (id==2)
        for (const auto& t:p.estate) if (t && t->color==Color::Mine) f[MineWorkerIncome]+=f[PayoutsLeft];
    if (id==3 || id==4 || id==15 || id==25) {
        for (int g=0; g<6; ++g) if (p.goods[g]) {
            ++f[SaleStacks]; f[SaleUnits]+=p.goods[g];
            if (id==15) f[ReserveTargets]+=p.sold[g]==0;
            if (id==25) f[ReserveTargets]+=p.goods[g];
        }
        if (id==3) f[ExtraSilver]=f[SaleStacks];
        if (id==4) f[ExtraWorkers]=f[SaleStacks];
        // Goods already showing in depots, including types not held/sold.
        for (int g=0; g<6; ++g) {
            int visible=0;
            for (const auto& cargo:s.depotGoods) visible+=cargo[g];
            if (id==15) f[MarketTargets]+=visible>0 && !p.goods[g] && !p.sold[g];
            if (id==25) f[MarketTargets]+=visible;
        }
        return;
    }
    if (id==13 || id==14) {
        f[ExtraSilver]=int(id==13);
        f[ExtraWorkers]=2*int(id==14);
        State recruit=s;
        recruit.effect=Effect::None;
        for (const Action& move:legalActions(recruit)) if (move.kind==Kind::Workers && move.die>=0) {
            State after=recruit;
            applyActionEffects(after,move);
            if (id==13) {
                State ordinary=after;
                --ordinary.players[s.active].silver;
                f[PurchaseUnlocked]|=purchaseOpen(after) && !purchaseOpen(ordinary);
            } else {
                f[NewlyAffordableNow]=std::max(f[NewlyAffordableNow],
                    unlockedByWorkers(after,after.players[s.active].workers-2));
            }
        }
        return;
    }
    if (id==26) {
        std::array<int,6> empty{};
        for (int i=0;i<37;++i) if (!p.estate[i]) ++empty[int(board(p.map)[i].color)];
        for (int c=0;c<6;++c) if (s.bonusClaims[c]<2 && !p.bonuses[c]) {
            f[ColorsOneShort]+=empty[c]==1;
            f[ColorsTwoShort]+=empty[c]==2;
        }
        return;
    }
    std::vector<Tile> market;
    for (const auto& depot:s.depots) market.insert(market.end(),depot.begin(),depot.end());
    if (id==6) {
        std::vector<Tile> numbered;
        for (int d=0;d<6;++d) numbered.insert(numbered.end(),s.depots[d].begin(),s.depots[d].end());
        f[MarketTargets]=uniqueTiles(numbered).size();
        if (!s.bought && p.silver>=2) f[ExtraBuyFaces]=f[MarketTargets];
        return;
    }
    std::array<bool,5> species{};
    for (const auto& t:p.estate) if (t && t->color==Color::Pasture) species[t->kind]=true;
    for (int source=0;source<2;++source) {
        std::set<int> newSpecies;
        const auto& supply=source ? market : p.storage;
        for (Tile t:uniqueTiles(supply)) {
            bool fits=false;
            for (int site=0;site<37;++site) {
                if (!canPlaceTile(p,t,site)) continue;
                fits=true;
                if (id==1 && !canPlaceTile(without,t,site)) ++f[source ? NewMarketSites : NewReserveSites];
                if (id==7 && t.color==Color::Pasture) {
                    int n=1;
                    for (int i:regions(p.map)[site]) if (p.estate[i] && p.estate[i]->kind==t.kind) ++n;
                    auto& best=f[source ? BestMarketHerdBonus : BestReserveHerdBonus];
                    best=std::max(best,n);
                }
            }
            if (!fits) continue;
            if ((id==2 && t.color==Color::Mine) ||
                (id>=16 && id<=23 && t.color==Color::Building && t.kind==scoringBuilding(id)))
                f[source ? MarketTargets : ReserveTargets]+=std::count_if(supply.begin(),supply.end(),
                    [&](Tile other){return tileFace(other)==tileFace(t);});
            if (id==24 && t.color==Color::Pasture && !species[t.kind]) newSpecies.insert(t.kind);
        }
        if (id==24) f[source ? MarketTargets : ReserveTargets]=newSpecies.size();
    }
}

inline void buildingPlan(const State& s, PlanFeatures& f) {
    if (s.effect==Effect::None) return;
    const auto& p=s.players[s.active];
    std::set<std::array<int,4>> distinct;
    std::set<int> fits;
    for (const auto& a:legalActions(s)) {
        if (a.kind==Kind::Skip) continue;
        int face=0, discard=a.discard<0 ? 0 : tileFace(p.storage[a.discard]);
        if (a.kind==Kind::Take) face=tileFace(s.depots[a.depot][a.tile]);
        if (a.kind==Kind::Place) face=tileFace(p.storage[a.tile]);
        if (!distinct.insert({face,a.cell,a.good,discard}).second) continue;
        ++f[BonusChoices];
        if (face) f[RewardFaces+face-1]=1;
        State next=s;
        applyActionEffects(next,a);
        const auto& q=next.players[s.active];
        f[BestBonusScore]=std::max(f[BestBonusScore],q.score-p.score);
        f[BestBonusKnowledge]=std::max(f[BestBonusKnowledge],endPoints(q).knowledge-endPoints(p).knowledge);
        f[BestBonusSilver]=std::max(f[BestBonusSilver],q.silver-p.silver);
        f[BestBonusWorkers]=std::max(f[BestBonusWorkers],q.workers-p.workers);
        f[ChainChoices]+=next.effect!=Effect::None;
        if (a.kind!=Kind::Take) continue;
        int t=a.discard<0 ? int(q.storage.size())-1 : a.discard;
        for (int site=0;site<37;++site) if (canPlaceTile(q,q.storage[t],site)) {
            fits.insert(face);
            State placed=next;
            Action move;
            move.kind=Kind::Place; move.cell=site; move.tile=t;
            applyActionEffects(placed,move);
            f[BestRewardPlacementScore]=std::max(f[BestRewardPlacementScore],placed.players[s.active].score-q.score);
        }
    }
    f[BuildableRewardFaces]=fits.size();
}

inline PlanFeatures placementPlan(const State& before,const State& after,const Tile& t) {
    PlanFeatures f{};
    if (t.color!=Color::Knowledge && t.color!=Color::Building) return f;
    const auto& p=before.players[before.active];
    const auto& q=after.players[after.active];
    f[PayoutsLeft]=6-after.phase;
    f[NaturalDiceLeft]=remainingDice(after);
    f[TilePoints]=q.score-p.score;
    f[TileWorkers]=q.workers-p.workers;
    f[TileSilver]=q.silver-p.silver;
    f[PurchaseUnlocked]=!purchaseOpen(before) && purchaseOpen(after);
    if (t.color==Color::Knowledge) knowledgePlan(after,t.kind,f);
    else {
        buildingPlan(after,f);
        if (t.kind==BoardingHouse) f[NewlyAffordableNow]=unlockedByWorkers(after,q.workers-4);
    }
    return f;
}
}
