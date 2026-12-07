// Public candidate paths. Only the offline annotator emits settlement targets.
#pragma once
#include "graph-plans.hpp"

namespace burgundy {
using BranchKey = std::array<int,8>;
using BranchTarget = std::array<int,7>;

// These quantities do not depend on turn advancement, hidden draws or future dice.
inline BranchTarget branchState(const State& s) {
    const auto& p=s.players[s.active];
    int mines=std::count_if(p.estate.begin(),p.estate.end(),[](const auto& t){return t && t->color==Color::Mine;});
    return {p.score,p.workers,p.silver,std::accumulate(p.goods.begin(),p.goods.end(),0),
            endPoints(p).knowledge, int(p.storage.size()), mines*int(p.knowledge[2])*(6-s.phase)};
}

template<class Emit>
void publicBranches(const State& start, const Action& root, Emit emit) {
    const auto& p=start.players[start.active];
    State next=start;
    applyActionEffects(next,root);
    const auto& q=next.players[start.active];
    constexpr int noFollow=8;
    // Parent site, follow-up kind, reward face, depot, good, replaced face, reward site,
    // and two bits indicating hypothetical placements of the parent and reward.
    emit(BranchKey{root.cell,noFollow,0,-1,-1,0,-1,0},next);
    auto building=[&](const State& installed,int parent,int hypothetical) {
        const auto& owner=installed.players[installed.active];
        if (hypothetical) emit(BranchKey{parent,noFollow,0,-1,-1,0,-1,1},installed);
        if (installed.effect==Effect::None) return;
        std::set<BranchKey> seen;
        for (const auto& choice:legalActions(installed)) {
            if (choice.kind==Kind::Skip) continue;
            int reward=0;
            if (choice.kind==Kind::Take) reward=tileFace(installed.depots[choice.depot][choice.tile]);
            if (choice.kind==Kind::Place) reward=tileFace(owner.storage[choice.tile]);
            int replaced=choice.discard<0 ? 0 : tileFace(owner.storage[choice.discard]);
            BranchKey key{parent,int(choice.kind),reward,choice.depot,choice.good,replaced,choice.cell,hypothetical};
            if (!seen.insert(key).second) continue;
            State chosen=installed;
            applyActionEffects(chosen,choice);
            emit(key,chosen);
            if (choice.kind!=Kind::Take) continue;
            const auto& recipient=chosen.players[chosen.active];
            int t=choice.discard<0 ? int(recipient.storage.size())-1 : choice.discard;
            for (int site=0;site<37;++site) if (canPlaceTile(recipient,recipient.storage[t],site)) {
                State placed=chosen;
                Action place;
                place.kind=Kind::Place; place.cell=site; place.tile=t;
                applyActionEffects(placed,place);
                key[6]=site; key[7]=hypothetical|2;
                emit(key,placed);
            }
        }
    };
    if (root.kind==Kind::Place && p.storage[root.tile].color==Color::Building)
        building(next,root.cell,0);
    if (root.kind!=Kind::Take && root.kind!=Kind::Buy) return;
    int t=root.discard<0 ? int(q.storage.size())-1 : root.discard;
    if (q.storage[t].color!=Color::Building) return;
    for (int site=0;site<37;++site) if (canPlaceTile(q,q.storage[t],site)) {
        State installed=next;
        Action place;
        place.kind=Kind::Place; place.cell=site; place.tile=t;
        applyActionEffects(installed,place);
        building(installed,site,1);
    }
}
}
