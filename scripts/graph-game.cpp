// Stream only public observations. In arena mode stdin supplies the fast player's move.
#include "game.hpp"
#include "graph-effects.hpp"
#include "graph-branches.hpp"
#include "graph-mobility.hpp"
#include "search.hpp"
#include <iostream>
#include <random>
#include <set>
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

void writeEffects(const State& s, const std::vector<Action>& moves, bool plans, bool mobility=false) {
    int knowledge = endPoints(s.players[s.active]).knowledge;
    Mobility before{};
    if (mobility) before=mobilityFeatures(s);
    list(moves, [&](const Action& a){
        PlanFeatures plan{};
        auto base=actionFeatures(s,a,knowledge,plans ? &plan : nullptr).values();
        if (!plans) { nums(base); return; }
        std::vector<int> all(base.begin(),base.end());
        all.insert(all.end(),plan.begin(),plan.end());
        if (mobility) {
            State next=s;
            applyActionEffects(next,a);
            auto after=mobilityFeatures(next);
            all.insert(all.end(),after.begin(),after.end());
            for (size_t i=0;i<after.size();++i) all.push_back(after[i]-before[i]);
        }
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
              bool effects, bool plans, bool entities, const std::string& fields="", bool mobility=false) {
    std::cout << "{" << fields << "\"p\":[";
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
    std::cout << ",\"usedKnowledge6\":" << s.usedKnowledge6;
    std::cout << ",\"claims\":";nums(s.bonusClaims);std::cout << ",\"phasegoods\":";nums(s.phaseGoods);
    std::cout << ",\"actions\":";list(moves,[&](const Action& a){ nums(actionKey(s,a)); });
    if (effects) { std::cout << ",\"effects\":"; writeEffects(s,moves,plans,mobility); }
    if (entities) { std::cout << ",\"branches\":"; writeBranches(s,moves,false); }
    std::cout << ",\"visits\":";nums(visits);std::cout << ",\"seat\":" << s.active << "}\n";
}
// Each public child is a decision point for its actual seat. Re-sample from that
// observation on the second ply so an unrevealed future is never available to its policy.
int readInt() {
    int value;
    if (!(std::cin>>value)) throw std::runtime_error("missing probe input");
    return value;
}
std::vector<int> readIndices(size_t legalCount) {
    int n=readInt();
    if (n<1 || size_t(n)>legalCount) throw std::runtime_error("invalid candidate count");
    std::vector<int> result(n);
    for (auto& id:result) {
        id=readInt();
        if (id<0 || size_t(id)>=legalCount) throw std::runtime_error("illegal candidate index");
    }
    return result;
}
int trialSearch(const State& state, const std::vector<Action>& moves, MctsBudget budget,
                std::chrono::steady_clock::time_point start, bool useModel) {
    const int trials = readInt();
    if (trials < 1) throw std::runtime_error("expected a positive visit count");
    std::vector<int> order;
    if (useModel) {
        order = readIndices(moves.size());
    } else {
        const int width = readInt();
        if (width < 1) throw std::runtime_error("expected a positive nomination width");
        std::set<std::array<int,10>> seen;
        for (int i : heuristicActionOrder(state, moves)) {
            if (seen.insert(actionKey(state, moves[i])).second) order.push_back(i);
            if (static_cast<int>(order.size()) == width) break;
        }
    }
    RootTrialStats stats;
    const int choice = guidedRootSearch(state, budget, start, order, trials, &stats);
    const auto selected = actionKey(state, moves[choice]);
    const bool selectedNominee = std::any_of(order.begin(), order.end(), [&](int i) {
        return actionKey(state, moves[i]) == selected;
    });
    std::cout << "{\"candidates\":" << stats.candidates << ",\"trials\":" << stats.trialVisits
              << ",\"simulations\":" << stats.simulations << ",\"selected_nominee\":"
              << (selectedNominee ? "true" : "false") << "}\n" << std::flush;
    return choice;
}
int puctSearch(const State& state, size_t moveCount, MctsBudget budget,
               std::chrono::steady_clock::time_point start) {
    double exploration;
    if (!(std::cin >> exploration)) throw std::runtime_error("missing PUCT constant");
    std::vector<double> priors(moveCount);
    for (double& p : priors)
        if (!(std::cin >> p)) throw std::runtime_error("missing root prior");
    std::vector<int> visits;
    const int choice = rootPuctSearch(state, budget, start, priors, exploration, visits);
    std::cout << "{\"choice\":" << choice << ",\"visits\":";
    nums(visits);
    std::cout << "}\n" << std::flush;
    return choice;
}
template<class Callback>
void successors(const State& s,const Action& a,int worlds,Callback emit) {
    for (int i=0;i<worlds;++i) {
        auto next=publicSearchWorld(s,i);
        apply(next,a);
        emit(next);
        if (next.finished || (s.phase==next.phase && s.round==next.round)) break;
    }
}
void writeProbeNode(const State& state,const std::vector<Action>& moves,int rootSeat,
                    int node,int parent,int reply,bool full,bool mobility=false) {
    auto margin=heuristicPlayerValue(state,rootSeat)-heuristicPlayerValue(state,1-rootSeat);
    std::string fields="\"node\":"+std::to_string(node)+",\"parent\":"+std::to_string(parent)+
        ",\"reply\":"+std::to_string(reply)+",\"margin\":"+std::to_string(margin)+",";
    if (state.finished) std::cout << '{' << fields << "\"terminal\":true}\n";
    else snapshot(state,moves,{},full,full,full,fields,mobility);
}
void probeTwoPlies(const State& root,const std::vector<Action>& moves, bool mobility) {
    int worlds=readInt();
    if (worlds<1 || worlds>16) throw std::runtime_error("invalid world count");
    auto candidates=readIndices(moves.size());
    int advice=heuristicFirstAction(root,moves);
    if (std::none_of(candidates.begin(),candidates.end(),[&](int id){
        return actionKey(root,moves[id])==actionKey(root,moves[advice]);
    })) candidates.push_back(advice);
    struct Child { State state; std::vector<Action> legal; int parent; };
    std::vector<Child> children;
    for (int id:candidates) successors(root,moves[id],worlds,[&](const State& next){
        auto legal=legalActions(next);
        writeProbeNode(next,legal,root.active,children.size(),id,-1,true,mobility);
        children.push_back({next,std::move(legal),id});
    });
    std::cout << "{\"end_batch\":true}\n" << std::flush;
    for (size_t n=0;n<children.size();++n) {
        const auto& child=children[n];
        if (child.state.finished) continue;
        for (int reply:readIndices(child.legal.size()))
            successors(child.state,child.legal[reply],worlds,[&](const State& leaf){
                writeProbeNode(leaf,{},root.active,n,child.parent,reply,false);
            });
    }
    std::cout << "{\"end_batch\":true}\n" << std::flush;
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
void annotate(bool plans, bool entities=false, bool mobility=false) {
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
        in >> std::ws;
        if (in.eof()) s.replayClassic6 = true; // archived positions predate worker purchases
        else {
            const int used = read();
            if (used != 0 && used != 1) throw std::runtime_error("invalid knowledge 6 flag");
            s.usedKnowledge6 = used;
        }
        std::string extra;
        if (in>>extra || p.map<1 || p.map>9) throw std::runtime_error("invalid public snapshot");
        auto moves=legalActions(s);
        std::cout << '[';
        list(moves,[&](const Action& a){nums(actionKey(s,a));});
        std::cout << ',';
        writeEffects(s,moves,plans,mobility);
        if (entities) { std::cout << ','; writeBranches(s,moves,true); }
        std::cout << "]\n";
    }
}
int main(int argc,char** argv) {
    try {
        if(argc==2 && std::string(argv[1])=="annotate"){ annotate(false); return 0; }
        if(argc==2 && std::string(argv[1])=="annotate-plans"){ annotate(true); return 0; }
        if(argc==2 && std::string(argv[1])=="annotate-entities"){ annotate(true,true); return 0; }
        if(argc==2 && std::string(argv[1])=="annotate-mobility"){ annotate(true,true,true); return 0; }
        if(argc==2 && std::string(argv[1])=="maps"){
            std::cout << '[';for(int map=1;map<=9;++map){
                if(map>1)std::cout<<',';
                list(board(map),[&,i=0](auto& c) mutable {
                    nums(std::vector<int>{c.q,c.r,c.die,int(c.color),regions(map)[i++].front()});
                });
            } std::cout << "]\n";return 0;
        }
        if(argc<4 || argc>6)throw std::runtime_error("usage: graph-game SEED MODEL_SEAT(-1 teacher, -2 two external players) MS [FEATURE_MASK: bits 0/1 effects, 2/3 plans, 4/5 entities, 6 round scores, 7 decision timings, 8 live, 9/10 mobility] [OPPONENT_MS]");
        unsigned seed=std::stoul(argv[1]); int modelSeat=std::stoi(argv[2]);
        MctsBudget budget;
        const std::string limit=argv[3];
        if (limit.rfind("sims=",0)==0) {
            budget.maxSimulations=std::stoi(limit.substr(5));
            if (modelSeat!=-1 || budget.maxSimulations<1)
                throw std::invalid_argument("sims=N requires teacher mode and N>0");
            budget.time=std::chrono::hours(1);
        } else budget.time=std::chrono::milliseconds(std::stoi(limit));
        MctsBudget opponentBudget = budget;
        if (argc == 6) {
            opponentBudget.time = std::chrono::milliseconds(std::stoi(argv[5]));
            if (modelSeat < 0 || opponentBudget.time.count() < 1)
                throw std::invalid_argument("OPPONENT_MS requires a native opponent and a positive budget");
        }
        std::mt19937 rng(seed^11371); std::vector<int> maps{1,1};
        if(modelSeat==-1 && rng()%2){for(int& m:maps)m=1+rng()%9;}
        State s=newGame(2,seed,maps);
        int featureMask=argc>=5 ? std::stoi(argv[4]) : 0;
        int mobilitySeats=(featureMask>>9)&3;
        int entitySeats=((featureMask>>4)&3)|mobilitySeats;
        int planSeats=((featureMask>>2)&3)|entitySeats;
        int effectSeats=(featureMask&3)|planSeats;
        std::vector<std::array<int,2>> roundScores;
        std::array<std::vector<int>,2> decisionMicros;
        while(!s.finished){
            int round=s.round;
            auto moves=legalActions(s);int k=0;
            if(moves.size()>1){
                const auto started=std::chrono::steady_clock::now();
                std::vector<int> visits;
                if(modelSeat==-1){
                    k=teacherAction(s,budget,visits);
                    snapshot(s,moves,visits,effectSeats & (1<<s.active),planSeats & (1<<s.active),entitySeats & (1<<s.active),"",mobilitySeats & (1<<s.active));
                } else if(modelSeat==-2 || modelSeat==s.active){
                    snapshot(s,moves,visits,effectSeats & (1<<s.active),planSeats & (1<<s.active),entitySeats & (1<<s.active),"",mobilitySeats & (1<<s.active));std::cout.flush();
                    k=readInt();
                    if (k==-3) { probeTwoPlies(s,moves,mobilitySeats & (1<<s.active)); k=readInt(); }
                    if (k==-4) k=guidedRootSearch(s,budget,started,readIndices(moves.size()));
                    else if (k==-6 || k==-7) k=trialSearch(s,moves,budget,started,k==-6);
                    else if (k==-8) k=puctSearch(s,moves.size(),budget,started);
                } else k=choose_action(s,2,opponentBudget,DuelSearch::V1);
                if (featureMask & 128) decisionMicros[s.active].push_back(
                    std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-started).count());
            }
            apply(s,moves.at(k));
            if (featureMask & 256) {
                std::cout << "{\"live\":true,\"phase\":" << s.phase << ",\"round\":" << s.round
                          << ",\"active\":" << s.active << ",\"round_ended\":" << (s.finished || s.round!=round)
                          << ",\"scores\":[" << s.players[0].score << ',' << s.players[1].score
                          << "]}\n" << std::flush;
            }
            if ((featureMask & 64) && (s.finished || s.round!=round))
                roundScores.push_back({s.players[0].score,s.players[1].score});
        }
        std::cout << "{\"scores\":";nums(std::vector<int>{s.players[0].score,s.players[1].score});
        if (featureMask & 64) { std::cout << ",\"round_scores\":"; list(roundScores,[](const auto& scores){nums(scores);}); }
        if (featureMask & 128) {std::cout << ",\"decision_us\":"; list(decisionMicros,[](const auto& values){nums(values);});}
        std::cout << ",\"winner\":"<<ranking(s).front()<<"}\n";
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
