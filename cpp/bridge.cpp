#include "game.hpp"
#include "search.hpp"
#include <algorithm>
#include <charconv>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <string_view>

using namespace burgundy;
namespace {
using std::string;
using std::ostream;

void quoted(ostream& out, const string& s) {
    out << '"';
    for (unsigned char c : s) {
        switch (c) {
        case '"': out << "\\\""; break;
        case '\\': out << "\\\\"; break;
        case '\n': out << "\\n"; break;
        case '\r': out << "\\r"; break;
        case '\t': out << "\\t"; break;
        default: if (c >= 32) out << c;
        }
    }
    out << '"';
}

template<class Seq, class Write>
void array(ostream& out, const Seq& seq, Write write) {
    out << '[';
    bool first = true;
    for (const auto& v : seq) {
        if (!first) out << ',';
        first = false;
        write(v);
    }
    out << ']';
}
template<class Seq> void numbers(ostream& out, const Seq& seq) {
    array(out, seq, [&](auto v){ out << +v; });
}
void tile(ostream& o, const Tile& t) {
    o << "{\"color\":" << int(t.color) << ",\"kind\":" << t.kind << ",\"count\":" << t.count << ",\"name\":";
    quoted(o, tileName(t));
    if (t.color == Color::Knowledge) {
        if (int kind = scoringBuilding(t.kind)) o << ",\"scoringBuilding\":" << kind;
    }
    o << ",\"desc\":"; quoted(o, tileDescription(t)); o << '}';
}
void player(ostream& o, const Player& p) {
    o << "{\"map\":" << p.map << ",\"score\":" << p.score << ",\"silver\":" << p.silver << ",\"workers\":" << p.workers << ",\"ships\":" << p.ships;
    o << ",\"dice\":"; numbers(o,p.dice);
    o << ",\"used\":"; numbers(o,p.used);
    o << ",\"goods\":"; numbers(o,p.goods);
    o << ",\"sold\":"; numbers(o,p.sold);
    o << ",\"bonuses\":"; numbers(o,p.bonuses);
    o << ",\"estate\":"; array(o,p.estate,[&](const auto& t){ if(t) tile(o,*t); else o << "null"; });
    o << ",\"storage\":"; array(o,p.storage,[&](const Tile& t){ tile(o,t); });
    auto f = p.finalPoints;
    o << ",\"finalPoints\": [" << f.goods << ',' << f.silver << ',' << f.workers << ',' << f.knowledge << "]}";
}
constexpr const char* kinds[] = {"take","place","sell","workers","buy","collect","skip","end","hire","copy"};
void action(ostream& o, const State& s, const Action& a) {
    o << "{\"kind\":\"" << kinds[int(a.kind)] << "\",\"die\":" << a.die << ",\"depot\":" << a.depot
      << ",\"tile\":" << a.tile << ",\"cell\":" << a.cell << ",\"good\":" << a.good << ",\"workers\":" << a.workers
      << ",\"discard\":" << a.discard << ",\"depot2\":" << a.depot2 << ",\"mask\":" << a.mask << ",\"label\":";
    quoted(o,actionLabel(s,a));
    o << '}';
}
struct Entry { int seat, phase, round, gain; string label; };
void play(State& s, const std::vector<Action>& choices, int index, std::vector<Entry>& log) {
    if(index<0 || static_cast<size_t>(index)>=choices.size()) throw std::runtime_error("行动编号无效，存档可能不兼容。");
    Entry e{s.active,s.phase,s.round,0,actionLabel(s,choices[index])};
    int before=s.players[e.seat].score;
    apply(s,choices[index]);
    e.gain=s.players[e.seat].score-before;
    log.push_back(e);
}
void snapshot(ostream& o, const State& s, const std::vector<Entry>& log, int choice,
              const RootTrialStats* stats, long long elapsedUs, int catalogSize) {
    o << "{\"choice\":" << choice << ",\"phase\":" << s.phase << ",\"round\":" << s.round << ",\"active\":" << s.active
      << ",\"finished\":" << (s.finished?"true":"false") << ",\"bought\":" << s.bought << ",\"effect\":" << int(s.effect) << ",\"white\":" << s.whiteDie;
    o << ",\"order\":"; numbers(o,s.order);
    o << ",\"track\":"; numbers(o,trackOrder(s));
    o << ",\"phaseGoods\":"; numbers(o,s.phaseGoods);
    o << ",\"ranking\":"; numbers(o,ranking(s));
    o << ",\"expansions\":{\"tiles\":" << ((s.expansions & NewTiles) ? "true" : "false")
      << ",\"whiteCastles\":" << ((s.expansions & WhiteCastles) ? "true" : "false")
      << ",\"inns\":" << ((s.expansions & Inns) ? "true" : "false") << "}";
    o << ",\"boardLabels\":[";
    for (int map=1; map<=catalogSize; ++map) {
        if (map>1) o << ',';
        quoted(o, boardLabel(map));
    }
    o << "],\"expertStarts\":[";
    for (int map=1; map<=catalogSize; ++map) {
        if (map>1) o << ',';
        numbers(o, expertCastleStarts(map));
    }
    o << "],\"boards\":[";
    for (int map=1; map<=catalogSize; ++map) {
        if (map>1) o << ',';
        array(o,board(map),[&](const Cell& c){ o << '[' << c.q << ',' << c.r << ',' << c.die << ',' << int(c.color) << ']'; });
    }
    o << ']';
    o << ",\"players\":"; array(o,s.players,[&](const Player& p){ player(o,p); });
    o << ",\"depots\":"; array(o,s.depots,[&](const auto& d){ array(o,d,[&](const Tile& t){tile(o,t);}); });
    o << ",\"depotGoods\":"; array(o,s.depotGoods,[&](const auto& g){ numbers(o,g); });
    o << ",\"actions\":"; array(o,legalActions(s),[&](const Action& a){ action(o,s,a); });
    o << ",\"log\":"; array(o,log,[&](const Entry& e){ o << '[' << e.seat << ',' << e.phase << ',' << e.round << ',' << e.gain << ','; quoted(o,e.label); o << ']'; });
    if (stats) {
        o << ",\"searchStats\":{\"elapsedUs\":" << elapsedUs << ",\"simulations\":" << stats->simulations
          << ",\"treeActions\":" << stats->treeActions << ",\"maxTreeDepth\":" << stats->maxTreeDepth
          << ",\"branchingDecisions\":" << stats->branchingDecisions
          << ",\"rootMoves\":" << stats->rootMoves << ",\"rootVisited\":" << stats->rootVisited
          << ",\"firstReplays\":" << stats->firstReplays << ",\"nextRoundCompared\":" << stats->nextRoundCompared
          << ",\"opponentPaths\":" << stats->opponentPaths << ",\"nextRoundPaths\":" << stats->nextRoundPaths
          << ",\"reusedReveals\":" << stats->reusedReveals << ",\"nextRoundForced\":" << stats->nextRoundForced
          << ",\"nextRoundNewMoves\":" << stats->nextRoundNewMoves << ",\"thirdRoundPaths\":" << stats->thirdRoundPaths
          << ",\"treePhaseEnds\":" << stats->treePhaseEnds << ",\"simulatedPhaseEnds\":" << stats->simulatedPhaseEnds
          << ",\"nextRoundDepthCounts\":";
        numbers(o, stats->nextRoundDepthCounts);
        o << ",\"turnDepthCounts\":";
        numbers(o, stats->turnDepthCounts);
        o << ",\"nextRoundTurnDepthCounts\":";
        numbers(o, stats->nextRoundTurnDepthCounts);
        o << ",\"opponentTurnPaths\":" << stats->opponentTurnPaths << ",\"turnPlan\":";
        numbers(o, stats->turnPlan);
        o << '}';
    }
    o << '}';
}
}

int main(int argc, char** argv) {
    try {
        MctsBudget budget;
        DuelSearch version = defaultDuelSearch;
        bool timeSpecified = false, reportStats = false, versionSpecified = false;
        unsigned tuningFlags = 0;
        for (int i = 1; i < argc; ++i) {
            const std::string_view option(argv[i]);
            if (option == "--search-stats") {
                reportStats = true;
                continue;
            }
            if (option == "--duel-turns") {
                if (budget.fullTurns) throw std::runtime_error("不能重复指定整回合搜索。");
                budget.fullTurns = true;
                continue;
            }
            if (option == "--duel-deep") {
                if (budget.deepActions) throw std::runtime_error("不能重复指定逐动作加深搜索。");
                budget.deepActions = true;
                continue;
            }
            if (option == "--duel-deeper") {
                if (budget.deeperActions) throw std::runtime_error("不能重复指定加深搜索。");
                budget.deeperActions = true;
                continue;
            }
            if (++i == argc) throw std::runtime_error("缺少搜索参数值。");
            const std::string_view limit(argv[i]);
            auto tune = [&](unsigned flag, int& field) {
                auto parsed = std::from_chars(limit.data(), limit.data() + limit.size(), field);
                if ((tuningFlags & flag) || parsed.ec != std::errc{} || parsed.ptr != limit.data() + limit.size() ||
                    !budget.tuning.valid())
                    throw std::runtime_error(std::string(option) + " 参数越界、格式无效或重复。");
                tuningFlags |= flag;
            };
            if (option == "--duel-width-pct") { tune(1, budget.tuning.widthPercent); continue; }
            if (option == "--duel-exploration-pct") { tune(2, budget.tuning.explorationPercent); continue; }
            if (option == "--duel-reveal-min") { tune(4, budget.tuning.minReveals); continue; }
            if (option == "--duel-fresh-every") { tune(8, budget.tuning.freshEvery); continue; }
            if (option == "--duel-horizon") {
                if (budget.horizon != DuelHorizon::Default) throw std::runtime_error("不能重复指定搜索深度。");
                if (limit == "tree4") budget.horizon = DuelHorizon::Tree4;
                else if (limit == "phase") budget.horizon = DuelHorizon::PhaseEnd;
                else if (limit == "six") budget.horizon = DuelHorizon::Six;
                else throw std::runtime_error("搜索深度可选 tree4、phase 或 six。");
                continue;
            }
            if (option == "--duel-search") {
                versionSpecified = true;
                if (limit == "v1") version = DuelSearch::V1;
                else if (limit == "v2") version = DuelSearch::V2;
                else if (limit == "v3") version = DuelSearch::V3;
                else if (limit == "v0.4" || limit == "v4") version = DuelSearch::V0_4;
                else if (limit == "v0.5") version = DuelSearch::V0_5;
                else if (limit == "v0.6") version = DuelSearch::V0_6;
                else if (limit == "v0.7") version = DuelSearch::V0_7;
                else if (limit == "v0.8") version = DuelSearch::V0_8;
                else if (limit == "v0.9") version = DuelSearch::V0_9;
                else if (limit == "catboost" || limit == "catboost120") version = DuelSearch::CatBoost;
                else throw std::runtime_error("双人搜索版本无效。");
                continue;
            }
            if (option == "--budget-ms") {
                int ms = 0;
                auto parsed = std::from_chars(limit.data(), limit.data() + limit.size(), ms);
                if (timeSpecified || parsed.ec != std::errc{} || parsed.ptr != limit.data() + limit.size() ||
                    ms < 1 || ms > 30000) throw std::runtime_error("每步时间预算无效或重复。");
                budget.time = std::chrono::milliseconds(ms);
                timeSpecified = true;
                continue;
            }
            // Fixed-count comparisons allow a slow position to exceed the
            // interactive one-second budget. Retain a safety timeout.
            if (option == "--fixed-simulations") {
                if (timeSpecified) throw std::runtime_error("不能同时指定等时与固定次数预算。");
                budget.time = std::chrono::seconds(30);
                timeSpecified = true;
            }
            else if (option != "--mcts-simulations") throw std::runtime_error("搜索参数无效。");
            auto parsed = std::from_chars(limit.data(), limit.data() + limit.size(), budget.maxSimulations);
            if (parsed.ec != std::errc{} || parsed.ptr != limit.data() + limit.size() || budget.maxSimulations < 1)
                throw std::runtime_error("模拟次数必须为正整数。");
        }
        int count,mode,level,size;
        uint32_t seed;
        if (!(std::cin>>count>>seed>>mode>>level>>size) || count<2 || count>4 || mode<0 || mode>2 || level<0 || level>(count==2?4:2) || size<0 || size>2000)
            throw std::runtime_error("无效的对局参数。");
        if (budget.fullTurns + budget.deepActions + budget.deeperActions > 1)
            throw std::runtime_error("只能指定一种搜索实验。");
        if (budget.fullTurns || budget.deepActions || budget.deeperActions) {
            // These switches predate the tree model and are specific to v0.4.
            if (!versionSpecified) version = DuelSearch::V0_4;
            if (count != 2 || version != DuelSearch::V0_4 || level != 2)
                throw std::runtime_error("深度实验只支持双人高级档 v0.4。");
        }
        const bool focused = budget.deeperActions || version == DuelSearch::V0_8 || usesPlanningValue(version);
        if (tuningFlags && (!focused || count != 2 || level != 2))
            throw std::runtime_error("树内参数只支持双人高级档 v0.4 --duel-deeper、v0.8、v0.9 或 catboost。");
        if (budget.horizon != DuelHorizon::Default && (count != 2 || level != 2 ||
            (version != DuelSearch::V0_4 && !focused)))
            throw std::runtime_error("搜索深度只支持双人高级档 v0.4、v0.8、v0.9 或 catboost。");
        std::vector<int> history(size), maps, castles;
        for(int& index : history)
            if(!(std::cin>>index)) throw std::runtime_error("存档不完整。");
        // 0/1 keep the original catalog and seed sequence for saved series.
        // 2 carries a module mask and one board and castle for every seat.
        int custom = 0, expansions = 0;
        if(std::cin >> custom && custom != 0) {
            if (custom != 1 && custom != 2) throw std::runtime_error("开局设置无效。");
            if (custom == 2 && (!(std::cin >> expansions) || (expansions & ~AllExpansions)))
                throw std::runtime_error("扩展设置无效。");
            maps.resize(count); castles.resize(count);
            for(int& id : maps)
                if(!(std::cin >> id) || id<1 || id>boardCount) throw std::runtime_error("公国编号无效。");
            for(int& cell : castles)
                if(!(std::cin >> cell) || cell < (count == 2 ? -2 : -1) || cell >= 37)
                    throw std::runtime_error("城堡位置无效。");
        }
        State s=newGame(count,seed,maps,castles,expansions);
        std::vector<Entry> log;
        for(int index : history) play(s,legalActions(s),index,log);
        RootTrialStats stats;
        auto* report = reportStats && mode ? &stats : nullptr;
        const auto start = std::chrono::steady_clock::now();
        int choice=mode?choose_action(s,level,budget,version,report):-1;
        const auto elapsed = std::chrono::steady_clock::now() - start;
        if(mode==2 && choice>=0) play(s,legalActions(s),choice,log);
        snapshot(std::cout,s,log,choice,report,std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count(),
                 custom == 2 || s.abilityModel ? boardCount : originalBoards);
    } catch (const std::exception& e) {
        std::cout << "{\"error\":";
        quoted(std::cout,e.what());
        std::cout << '}';
        return 1;
    }
}
