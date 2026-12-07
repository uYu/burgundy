// Stream only public observations. In arena mode stdin supplies the fast player's move.
#include "game.hpp"
#include "graph-effects.hpp"
#include "graph-branches.hpp"
#include "search.hpp"
#include <iostream>
#include <random>
#include <sstream>
#include <stdexcept>
using namespace burgundy;

template<class Items, class Write> void list(const Items& items, Write write) {
    std::cout << '[';
    bool first = true;
    for (const auto& item : items) {
        if (!first) std::cout << ',';
        write(item);
        first = false;
    }
    std::cout << ']';
}
template<class Items> void nums(const Items& items) {
    list(items, [](auto n){ std::cout << int(n); });
}
std::array<int,10> actionKey(const State& s, const Action& a) {
    const auto& p=s.players[s.active];
    int tile=0;
    if(a.kind==Kind::Place) tile=tileFace(p.storage.at(a.tile));
    if(a.kind==Kind::Take || a.kind==Kind::Buy) tile=tileFace(s.depots.at(a.depot).at(a.tile));
    return {int(a.kind),a.cell,tile,a.die<0?0:p.dice[a.die],a.workers,a.depot,a.good,a.mask,
            a.discard<0?0:tileFace(p.storage.at(a.discard)),a.depot2};
}

void writeEffects(const State& s, const std::vector<Action>& moves, bool plans) {
    int knowledge = endPoints(s.players[s.active]).knowledge;
    list(moves, [&](const Action& a){
        PlanFeatures plan{};
        auto base=actionFeatures(s,a,knowledge,plans ? &plan : nullptr).values();
        if (!plans) { nums(base); return; }
        std::vector<int> all(base.begin(),base.end());
        all.insert(all.end(),plan.begin(),plan.end());
        nums(all);
    });
}

void writeBranches(const State& s, const std::vector<Action>& moves, bool targets) {
    BranchTarget before{};
    if (targets) before=branchState(s);
    list(moves,[&](const Action& a) {
        std::cout << '[';
        bool first=true;
        publicBranches(s,a,[&](const BranchKey& key,const State& after) {
            if (!first) std::cout << ',';
            first=false;
            std::vector<int> values(key.begin(),key.end());
            if (targets) {
                auto next=branchState(after);
                for (size_t i=0;i<before.size();++i) values.push_back(next[i]-before[i]);
            }
            nums(values);
        });
        std::cout << ']';
    });
}
void snapshot(const State& s, const std::vector<Action>& moves, const std::vector<int>& visits,
              bool effects, bool plans, bool entities) {
    std::cout << "{\"p\":[";
    for (int role=0; role<2; ++role) {
        int seat=(s.active+role)%2;
        auto& p=s.players[seat];
        if(role) std::cout << ',';
        std::cout << '[';
        list(p.estate, [](auto& t){std::cout << (t ? tileFace(*t) : 0);});
        std::cout << ',';list(p.storage, [](auto& t){std::cout << tileFace(t);});
        std::cout << ',';nums(std::vector<int>{p.map,p.score,p.workers,p.silver,p.ships,p.dice[0],p.dice[1],
                p.used[0],p.used[1],trackOrder(s).front()==seat});
        std::cout << ',';nums(p.goods);std::cout << ',';nums(p.sold);std::cout << ',';nums(p.bonuses);std::cout << ']';
    }
    std::cout << "],\"depots\":";list(s.depots,[](auto& depot){list(depot,[](auto& t){std::cout << tileFace(t);});});
    std::cout << ",\"cargo\":";list(s.depotGoods,[](auto& g){nums(g);});
    std::cout << ",\"global\":";nums(std::vector<int>{s.phase,s.round,s.whiteDie,int(s.effect),s.bought,s.turnIndex});
    std::cout << ",\"claims\":";nums(s.bonusClaims);std::cout << ",\"phasegoods\":";nums(s.phaseGoods);
    std::cout << ",\"actions\":";list(moves,[&](const Action& a){ nums(actionKey(s,a)); });
    if (effects) { std::cout << ",\"effects\":"; writeEffects(s,moves,plans); }
    if (entities) { std::cout << ",\"branches\":"; writeBranches(s,moves,false); }
    std::cout << ",\"visits\":";nums(visits);std::cout << ",\"seat\":" << s.active << "}\n";
}
// Reconstruct exactly the public fields needed for deterministic action features
// from archived two-player snapshots. The acting player is always at index zero.
Tile fromFace(int id) {
    if (id<1 || id>49) throw std::runtime_error("invalid public tile face");
    if (id<=3) return {static_cast<Color>(id-1)};
    if (id<16) return {Color::Pasture,1+(id-4)/3,2+(id-4)%3};
    if (id<24) return {Color::Building,1+id-16};
    return {Color::Knowledge,1+id-24};
}
void annotate(bool plans, bool entities=false) {
    for (std::string line; std::getline(std::cin,line);) {
        std::istringstream in(line);
        auto read = [&] { int n; if (!(in>>n)) throw std::runtime_error("incomplete public snapshot"); return n; };
        auto tiles = [&](std::vector<Tile>& out) {
            int n=read();
            if (n<0 || n>100) throw std::runtime_error("invalid public pile size");
            while (n--) out.push_back(fromFace(read()));
        };
        auto fill = [&](auto& out){ for (auto& n:out) n=read(); };
        State s;
        s.players.resize(2);
        auto& p=s.players[0];
        p.map=read(); p.score=read(); p.workers=read(); p.silver=read(); p.ships=read();
        fill(p.dice); fill(p.used);
        for (auto& cell:p.estate) {
            int id=read();
            if (id) {
                cell=fromFace(id);
                if (cell->color==Color::Knowledge) p.knowledge[cell->kind]=true;
            }
        }
        tiles(p.storage); fill(p.goods); fill(p.sold); fill(p.bonuses);
        s.phase=read(); s.round=read(); s.whiteDie=read(); s.effect=static_cast<Effect>(read());
        s.bought=read(); s.turnIndex=read(); fill(s.bonusClaims);
        for (auto& depot:s.depots) tiles(depot);
        for (auto& cargo:s.depotGoods) fill(cargo);
        std::string extra;
        if (in>>extra || p.map<1 || p.map>9) throw std::runtime_error("invalid public snapshot");
        auto moves=legalActions(s);
        std::cout << '[';
        list(moves,[&](const Action& a){nums(actionKey(s,a));});
        std::cout << ',';
        writeEffects(s,moves,plans);
        if (entities) { std::cout << ','; writeBranches(s,moves,true); }
        std::cout << "]\n";
    }
}
int main(int argc,char** argv) {
    try {
        if(argc==2 && std::string(argv[1])=="annotate"){ annotate(false); return 0; }
        if(argc==2 && std::string(argv[1])=="annotate-plans"){ annotate(true); return 0; }
        if(argc==2 && std::string(argv[1])=="annotate-entities"){ annotate(true,true); return 0; }
        if(argc==2 && std::string(argv[1])=="maps"){
            std::cout << '[';for(int map=1;map<=9;++map){
                if(map>1)std::cout<<',';
                list(board(map),[&,i=0](auto& c) mutable {
                    nums(std::vector<int>{c.q,c.r,c.die,int(c.color),regions(map)[i++].front()});
                });
            } std::cout << "]\n";return 0;
        }
        if(argc!=4 && argc!=5)throw std::runtime_error("usage: graph-game SEED MODEL_SEAT(-1 teacher, -2 two external players) MS [FEATURE_MASK: bits 0/1 effects, bits 2/3 plans, bits 4/5 entities for seats 0/1]");
        unsigned seed=std::stoul(argv[1]); int modelSeat=std::stoi(argv[2]);
        MctsBudget budget;budget.time=std::chrono::milliseconds(std::stoi(argv[3]));
        std::mt19937 rng(seed^11371); std::vector<int> maps{1,1};
        if(modelSeat==-1 && rng()%2){for(int& m:maps)m=1+rng()%9;}
        State s=newGame(2,seed,maps);
        int featureMask=argc==5 ? std::stoi(argv[4]) : 0;
        int entitySeats=(featureMask>>4)&3;
        int planSeats=((featureMask>>2)&3)|entitySeats;
        int effectSeats=(featureMask&3)|planSeats;
        std::vector<std::array<int,2>> roundScores;
        while(!s.finished){
            int round=s.round;
            auto moves=legalActions(s);int k=0;
            if(moves.size()>1){
                std::vector<int> visits;
                if(modelSeat==-1){
                    k=teacherAction(s,budget,visits);
                    snapshot(s,moves,visits,effectSeats & (1<<s.active),planSeats & (1<<s.active),entitySeats & (1<<s.active));
                } else if(modelSeat==-2 || modelSeat==s.active){
                    snapshot(s,moves,visits,effectSeats & (1<<s.active),planSeats & (1<<s.active),entitySeats & (1<<s.active));std::cout.flush();
                    if(!(std::cin>>k))throw std::runtime_error("missing policy reply");
                } else k=choose_action(s,2,budget);
            }
            apply(s,moves.at(k));
            if ((featureMask & 64) && (s.finished || s.round!=round))
                roundScores.push_back({s.players[0].score,s.players[1].score});
        }
        std::cout << "{\"scores\":";nums(std::vector<int>{s.players[0].score,s.players[1].score});
        if (featureMask & 64) { std::cout << ",\"round_scores\":"; list(roundScores,[](const auto& scores){nums(scores);}); }
        std::cout << ",\"winner\":"<<ranking(s).front()<<"}\n";
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
