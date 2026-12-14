#pragma once
#include "graph-plans.hpp"

namespace burgundy {
// The six rows use a hypothetical fresh die, holding the public market fixed.
// Scores include deterministic placement and sale rewards, before bonus choices.
constexpr int pipWidth = 12;
using Mobility = std::array<int, 6*pipWidth + 8>;

inline Mobility mobilityFeatures(const State& s) {
    Mobility out{};
    Player p = s.players[s.active];
    std::array<int,37> uses{};
    std::array<std::array<bool,6>,6> pairs{};
    int* summary = out.data() + 6*pipWidth;
    for (int d=0; d<6; ++d) {
        int* f = out.data()+d*pipWidth;
        f[0]=f[1]=f[2]=4; // No such target. Circular distance is at most three.
    }
    // Test whether a productive first action can be followed by a placement
    // or sale. Do not speculate about resolving a pending bonus or new supplies.
    auto record = [&](int type, int target, int reward, bool closes, bool bonus,
                      const State* after) {
        std::array<int,6> second;
        second.fill(99);
        if (after && after->effect==Effect::None) {
            Player q=after->players[s.active];
            for (int site=0;site<37;++site) {
                if (std::none_of(q.storage.begin(),q.storage.end(),[&](const Tile& t){
                    return canPlaceTile(q,t,site);
                })) continue;
                for (int j=0;j<6;++j) {
                    q.dice[0]=j+1;
                    second[j]=std::min(second[j],placementWorkerCost(q,0,site));
                }
            }
            for (int good=0;good<6;++good) if (q.goods[good]) {
                for (int j=0;j<6;++j) {
                    q.dice[0]=j+1;
                    second[j]=std::min(second[j],saleWorkerCost(q,0,good));
                }
            }
        }
        for (int d=0;d<6;++d) {
            p.dice[0]=d+1;
            int cost = type==0 ? placementWorkerCost(p,0,target) :
                       type==1 ? saleWorkerCost(p,0,target) : depotWorkerCost(p,0,target);
            int* f=out.data()+d*pipWidth;
            f[type]=std::min(f[type],cost);
            if (cost>p.workers) continue;
            f[3+type]++;
            f[6]+=cost==0;
            f[7]+=closes;
            f[8]+=bonus;
            f[9]=std::max(f[9],reward);
            f[10]+=reward;
            if (f[3]+f[4]+f[5]==1 || reward<f[11]) f[11]=reward;
            if (after) for (int j=0;j<6;++j)
                if (second[j]+cost<=after->players[s.active].workers) pairs[d][j]=true;
        }
    };
    for (size_t i=0;i<p.storage.size();++i) {
        const auto& tile=p.storage[i];
        bool duplicate=false;
        for (size_t k=0;k<i;++k) if (tileFace(tile)==tileFace(p.storage[k])) duplicate=true;
        int sites=0;
        for (int site=0;site<37;++site) if (canPlaceTile(p,tile,site)) {
            ++sites;
            ++uses[site];
            if (duplicate) continue;
            State after=s;
            after.effect=Effect::None;
            Action a;
            a.kind=Kind::Place; a.cell=site; a.tile=i;
            auto points=applyActionEffects(after,a);
            record(0,site,after.players[s.active].score-p.score,points.region>0,after.effect!=Effect::None,&after);
        }
        summary[0]+=sites;
        summary[1]+=sites==0;
    }
    for (int n:uses) summary[2]+=n>1;
    for (int g=0;g<6;++g) if (p.goods[g]) {
        State after=s;
        after.effect=Effect::None;
        Action sale;
        sale.kind=Kind::Sell; sale.good=g;
        applyActionEffects(after,sale);
        record(1,g,after.players[s.active].score-p.score,false,false,&after);
    }
    for (int d=0;d<6;++d) for (auto t:uniqueTiles(s.depots[d])) {
        bool buildable=false;
        for (int site=0;site<37 && !buildable;++site) buildable=canPlaceTile(p,t,site);
        if (!buildable) continue;
        // A full reserve would need a discard. Count the target once, and
        // omit it from the conservative two-die estimate.
        State after=s;
        after.effect=Effect::None;
        after.players[s.active].storage.push_back(t);
        record(2,d,0,false,false,p.storage.size()<3 ? &after : nullptr);
    }
    for (int d=0;d<6;++d) {
        int* f=out.data()+d*pipWidth;
        const int count=f[3]+f[4]+f[5];
        if (count) f[10]=(10*f[10]+count/2)/count;
        summary[3]+=f[6]>0;
        summary[4]+=count>0;
        for (int j=0;j<6;++j) summary[5]+=pairs[d][j] || pairs[j][d];
    }
    for (int i=0;i<37;++i) {
        const auto& region=regions(p.map)[i];
        if (i!=region.front()) continue;
        int empty=std::count_if(region.begin(),region.end(),[&](int site){return !p.estate[site];});
        summary[6]+=empty==1;
        summary[7]+=empty==2;
    }
    return out;
}
}
