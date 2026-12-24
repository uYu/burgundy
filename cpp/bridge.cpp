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
    KnowledgeScores scores;
    const auto projected = endPoints(p, &scores);
    const auto totals = [&](const FinalPoints& points) {
        o << '[' << points.goods << ',' << points.silver << ',' << points.workers << ',' << points.knowledge << ']';
    };
    o << ",\"finalPoints\":"; totals(p.finalPoints);
    o << ",\"projectedPoints\":"; totals(projected);
    o << ",\"knowledgeScores\":"; numbers(o, scores);
    o << '}';
}
constexpr const char* kinds[] = {"take","place","sell","workers","buy","collect","skip","end","hire","copy"};
void preview(ostream& out, const PublicState& state, const Action& move) {
    if (move.kind == Kind::End || move.kind == Kind::Skip || move.kind == Kind::Collect) return;
    PublicState next = state;
    const auto points = applyActionEffects(next, move);
    const auto& before = state.players[state.active];
    const auto& after = next.players[state.active];
    out << ",\"preview\":{";
    if (move.kind == Kind::Take || move.kind == Kind::Buy) {
        const int slot = move.discard >= 0 ? move.discard : static_cast<int>(before.storage.size());
        auto builds = legalActions(next);
        builds.erase(std::remove_if(builds.begin(), builds.end(), [&](const Action& option) {
            return option.kind != Kind::Place || option.tile != slot;
        }), builds.end());
        out << "\"builds\":";
        array(out, builds, [&](const Action& build) {
            out << "{\"die\":" << build.die << ",\"cell\":" << build.cell << ",\"workers\":" << build.workers << '}';
        });
    } else {
        out << "\"score\":" << after.score - before.score
            << ",\"silver\":" << after.silver - before.silver
            << ",\"workers\":" << after.workers - before.workers + move.workers;
        if (move.kind == Kind::Place) {
            out << ",\"area\":" << points.region - points.phaseBonus
                << ",\"phase\":" << points.phaseBonus << ",\"color\":" << points.colorBonus
                << ",\"effect\":" << int(next.effect);
            if (next.effect != Effect::None) {
                const auto choices = legalActions(next);
                out << ",\"hasBonus\":" << std::any_of(choices.begin(), choices.end(), [](const Action& option) {
                    return option.kind != Kind::Skip && (option.kind != Kind::Collect || option.mask);
                });
            }
        }
    }
    out << '}';
}
void placementSites(ostream& out, const PublicState& state) {
    const auto& player = state.players[state.active];
    PlacementIndex sites(boardIndex(player.map));
    for (int cell = 0; cell < 37; ++cell)
        if (player.estate[cell]) sites.add(cell, *player.estate[cell]);
    out << ",\"placementSites\":[";
    for (int cell = 0; cell < 37; ++cell) {
        if (cell) out << ',';
        if (!(sites.open & cellBit(cell))) {
            out << "null";
            continue;
        }
        out << "{\"workers\":[" << placementWorkerCost(player, 0, cell) << ','
            << placementWorkerCost(player, 1, cell) << "],\"allowed\":";
        array(out, player.storage, [&](const Tile& piece) {
            out << bool(sites.allowed(player, piece) & cellBit(cell));
        });
        if (state.effect == Effect::WhiteCastle)
            out << ",\"whiteWorkers\":" << placementRollCost(player, state.whiteDie, cell);
        out << '}';
    }
    out << ']';
}
void action(ostream& o, const State& s, const Action& a) {
    o << "{\"kind\":\"" << kinds[int(a.kind)] << "\",\"die\":" << a.die << ",\"depot\":" << a.depot
      << ",\"tile\":" << a.tile << ",\"cell\":" << a.cell << ",\"good\":" << a.good << ",\"workers\":" << a.workers
      << ",\"discard\":" << a.discard << ",\"depot2\":" << a.depot2 << ",\"mask\":" << a.mask << ",\"label\":";
    quoted(o,actionLabel(s,a));
    preview(o, s, a);
    o << '}';
}
struct Entry {
    int seat, phase, round;
    string label;
    Action move;
    ActionReport report{};
    int slot = -1;
    int face = 0, quantity = 0;
    std::optional<Tile> piece{};
};
void play(State& s, const std::vector<Action>& choices, int index, std::vector<Entry>& log) {
    if(index<0 || static_cast<size_t>(index)>=choices.size()) throw std::runtime_error("行动编号无效，存档可能不兼容。");
    const auto& move = choices[index];
    Entry entry{s.active, s.phase, s.round, actionLabel(s, move), move};
    const auto& actor = s.players[s.active];
    if (move.die >= 0) entry.face = actor.dice[move.die];
    if (move.kind == Kind::Sell) entry.quantity = actor.goods[move.good];
    if (move.kind == Kind::Place) entry.piece = actor.storage[move.tile];
    if (move.kind == Kind::Take || move.kind == Kind::Buy) {
        entry.slot = move.discard >= 0 ? move.discard : static_cast<int>(actor.storage.size());
        entry.piece = s.depots[move.depot][move.tile];
    }
    if (move.kind == Kind::Collect) {
        const auto loaded = [&](int depot) {
            if (depot < 0) return false;
            for (int good = 0; good < 6; ++good)
                if ((move.mask & (1 << good)) && s.depotGoods[depot][good]) return true;
            return false;
        };
        if (!loaded(move.depot)) entry.move.depot = -1;
        if (!loaded(move.depot2)) entry.move.depot2 = -1;
    }
    apply(s, move, &entry.report);
    log.push_back(entry);
}
void snapshot(ostream& o, const State& s, const std::vector<Entry>& log, int choice,
              const RootTrialStats* stats, long long elapsedUs, int catalogSize) {
    o << "{\"choice\":" << choice << ",\"phase\":" << s.phase << ",\"round\":" << s.round << ",\"active\":" << s.active
      << ",\"finished\":" << (s.finished?"true":"false") << ",\"bought\":" << s.bought << ",\"usedKnowledge6\":" << s.usedKnowledge6
      << ",\"effect\":" << int(s.effect) << ",\"white\":" << s.whiteDie;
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
    placementSites(o, s);
    o << ",\"actions\":"; array(o,legalActions(s),[&](const Action& a){ action(o,s,a); });
    o << ",\"log\":"; array(o, log, [&](const Entry& entry) {
        const auto& move = entry.move;
        const auto& report = entry.report;
        const auto& points = report.points;
        o << '[' << entry.seat << ',' << entry.phase << ',' << entry.round << ',' << report.score << ',';
        quoted(o, entry.label);
        o << ",{\"kind\":\"" << kinds[int(move.kind)] << "\",\"cell\":" << move.cell << ",\"slot\":" << entry.slot
          << ",\"depot\":" << move.depot << ",\"depot2\":" << move.depot2 << ",\"area\":" << points.region - points.phaseBonus
          << ",\"phase\":" << points.phaseBonus << ",\"color\":" << points.colorBonus << ",\"silver\":" << report.silver
          << ",\"workers\":" << report.workers << ",\"ships\":" << report.ships
          << ",\"die\":" << move.die << ",\"face\":" << entry.face << ",\"cost\":" << move.workers;
        if (entry.quantity)
            o << ",\"good\":" << move.good << ",\"quantity\":" << entry.quantity;
        if (entry.piece) {
            o << ",\"piece\":";
            tile(o, *entry.piece);
        }
        o << "}]";
    });
    if (stats) {
        o << ",\"searchStats\":{\"elapsedUs\":" << elapsedUs << ",\"simulations\":" << stats->simulations
          << ",\"treeActions\":" << stats->treeActions << ",\"maxTreeDepth\":" << stats->maxTreeDepth
          << ",\"branchingDecisions\":" << stats->branchingDecisions
          << ",\"rootMoves\":" << stats->rootMoves << ",\"rootVisited\":" << stats->rootVisited
          << ",\"firstReplays\":" << stats->firstReplays << ",\"nextRoundCompared\":" << stats->nextRoundCompared
          << ",\"opponentPaths\":" << stats->opponentPaths << ",\"nextRoundPaths\":" << stats->nextRoundPaths
          << ",\"reusedReveals\":" << stats->reusedReveals << ",\"nextRoundForced\":" << stats->nextRoundForced
          << ",\"reusedProjections\":" << stats->reusedProjections
          << ",\"nextRoundNewMoves\":" << stats->nextRoundNewMoves << ",\"thirdRoundPaths\":" << stats->thirdRoundPaths
          << ",\"thirdRoundCompared\":" << stats->thirdRoundCompared << ",\"fourthRoundPaths\":" << stats->fourthRoundPaths
          << ",\"fourthRoundCompared\":" << stats->fourthRoundCompared << ",\"fifthRoundPaths\":" << stats->fifthRoundPaths
          << ",\"sixthRoundPaths\":" << stats->sixthRoundPaths
          << ",\"treePhaseEnds\":" << stats->treePhaseEnds << ",\"simulatedPhaseEnds\":" << stats->simulatedPhaseEnds
          << ",\"lastTurnChecks\":" << stats->lastTurnChecks << ",\"lastTurnImprovements\":" << stats->lastTurnImprovements
          << ",\"shortChoice\":" << stats->shortChoice << ",\"challenger\":" << stats->challenger
          << ",\"pairedWorlds\":" << stats->pairedWorlds << ",\"winsGained\":" << stats->winsGained
          << ",\"winsLost\":" << stats->winsLost
          << ",\"lastRollCases\":" << stats->lastRollCases << ",\"lastRollWeight\":" << stats->lastRollWeight
          << ",\"lastRollChoices\":";
        numbers(o, stats->lastRollChoices);
        if (!stats->perWorker.empty()) {
            o << ",\"perWorker\":";
            numbers(o, stats->perWorker);
            o << ",\"collisions\":" << stats->collisions;
        }
        o << ",\"lastRollWins\":";
        numbers(o, stats->lastRollWins);
        o << ",\"turnBeamNodes\":";
        numbers(o, stats->turnBeamNodes);
        o << ",\"turnBeamAdded\":";
        numbers(o, stats->turnBeamAdded);
        o << ",\"turnBeamTried\":";
        numbers(o, stats->turnBeamTried);
        o << ",\"turnBeamLeaders\":";
        numbers(o, stats->turnBeamLeaders);
        o << ",\"turnExtraNodes\":";
        numbers(o, stats->turnExtraNodes);
        o << ",\"turnExtraTried\":";
        numbers(o, stats->turnExtraTried);
        o << ",\"turnExtraLeaders\":";
        numbers(o, stats->turnExtraLeaders);
        o << ",\"wideTurnNodes\":";
        numbers(o, stats->wideTurnNodes);
        o << ",\"nextRoundDepthCounts\":";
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
        bool timeSpecified = false, reportStats = false, versionSpecified = false, beamSpecified = false;
        int classicSteps = 0;
        unsigned tuningFlags = 0;
        for (int i = 1; i < argc; ++i) {
            const std::string_view option(argv[i]);
            if (option == "--search-stats") {
                reportStats = true;
                continue;
            }
            if (option == "--duel-shared") {
                if (budget.sharedTree) throw std::runtime_error("不能重复指定共享树。");
                budget.sharedTree = true;
                continue;
            }
            if (option == "--duel-pure") {
                if (budget.pureMcts) throw std::runtime_error("不能重复指定纯 MCTS。");
                budget.pureMcts = true;
                continue;
            }
            if (option == "--duel-endgame") {
                if (budget.checkLastTurn) throw std::runtime_error("不能重复指定末轮推演。");
                budget.checkLastTurn = true;
                continue;
            }
            if (option == "--duel-last-roll") {
                if (budget.lastRoll) throw std::runtime_error("不能重复指定末轮骰局复核。");
                budget.lastRoll = true;
                continue;
            }
            if (option == "--duel-first-turn-only" || option == "--duel-next-round-only") {
                if (budget.turnScope != TurnScope::All) throw std::runtime_error("不能重复指定整回合加宽范围。");
                budget.turnScope = option == "--duel-first-turn-only" ? TurnScope::FirstTurn : TurnScope::NextRound;
                continue;
            }
            if (option == "--duel-turns") {
                if (budget.fullTurns) throw std::runtime_error("不能重复指定整回合搜索。");
                budget.fullTurns = true;
                continue;
            }
            if (option == "--duel-future-turns" || option == "--duel-layered" || option == "--duel-adaptive") {
                if (budget.futureTurns != FutureTurns::Off) throw std::runtime_error("不能重复指定跨轮整回合搜索。");
                budget.futureTurns = option == "--duel-adaptive" ? FutureTurns::Adaptive :
                                     option == "--duel-layered" ? FutureTurns::Layered : FutureTurns::Standard;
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
            if (option == "--duel-turn-pace") {
                if (budget.turnPace != TurnPace::Default) throw std::runtime_error("不能重复指定候选开放节奏。");
                if (limit == "fast") budget.turnPace = TurnPace::Fast;
                else if (limit == "all") budget.turnPace = TurnPace::All;
                else if (limit == "32") budget.turnPace = TurnPace::Every32;
                else if (limit == "64") budget.turnPace = TurnPace::Every64;
                else throw std::runtime_error("候选开放节奏可选 all、fast、32 或 64。");
                continue;
            }
            if (option == "--duel-turn-beam") {
                if (beamSpecified || (limit != "4" && limit != "8" && limit != "16"))
                    throw std::runtime_error("整回合束宽可选 4、8 或 16，不能重复指定。");
                beamSpecified = true;
                budget.turnBeam = limit == "4" ? 4 : limit == "8" ? 8 : 16;
                continue;
            }
            if (option == "--classic-steps") {
                auto parsed = std::from_chars(limit.data(), limit.data() + limit.size(), classicSteps);
                if (parsed.ec != std::errc{} || parsed.ptr != limit.data() + limit.size() || classicSteps < 0)
                    throw std::runtime_error("旧版行动步数无效。");
                continue;
            }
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
            if (option == "--duel-finale") {
                if (budget.finale != DuelFinale::Default) throw std::runtime_error("不能重复指定第五阶段实验。");
                if (limit == "margin") budget.finale = DuelFinale::Margin;
                else if (limit == "wins") budget.finale = DuelFinale::WinReview;
                else throw std::runtime_error("第五阶段实验可选 margin 或 wins。");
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
        if (budget.turnScope != TurnScope::All && budget.turnBeam == 4)
            throw std::runtime_error("限定整回合加宽范围需要束宽 8 或 16。");
        if ((beamSpecified || budget.turnPace != TurnPace::Default) && budget.futureTurns != FutureTurns::Layered)
            throw std::runtime_error("整回合束宽和逐条开放需要 --duel-layered。");
        if (budget.pureMcts && tuningFlags)
            throw std::runtime_error("纯 MCTS 使用固定 UCT 参数。");
        if (budget.fullTurns + budget.deepActions + budget.deeperActions > 1)
            throw std::runtime_error("只能指定一种搜索实验。");
        if (budget.fullTurns || budget.deepActions || budget.deeperActions) {
            // These switches predate the tree model and are specific to v0.4.
            if (!versionSpecified) version = DuelSearch::V0_4;
            if (count != 2 || version != DuelSearch::V0_4 || level != 2)
                throw std::runtime_error("深度实验只支持双人高级档 v0.4。");
        }
        if (budget.checkLastTurn && (version != DuelSearch::CatBoost || count != 2 || level != 2))
            throw std::runtime_error("末轮推演实验只支持双人高级档 CatBoost。");
        if (budget.lastRoll && (version != DuelSearch::CatBoost || count != 2 || level != 2 ||
                                budget.finale != DuelFinale::Default))
            throw std::runtime_error("末轮骰局复核只支持双人高级档 CatBoost，不能与第五阶段实验混用。");
        if (budget.futureTurns != FutureTurns::Off && (version != DuelSearch::CatBoost || count != 2 || level != 2))
            throw std::runtime_error("跨轮整回合搜索只支持双人高级档 CatBoost。");
        if (layeredTurns(budget.futureTurns) && tuningFlags)
            throw std::runtime_error("分层搜索已预设树内参数。");
        if (budget.finale != DuelFinale::Default && (version != DuelSearch::CatBoost || count != 2 || level != 2 ||
            budget.checkLastTurn || budget.horizon != DuelHorizon::Default))
            throw std::runtime_error("第五阶段实验只支持双人高级档 CatBoost，不能与其他深度或末轮实验混用。");
        const bool focused = budget.deeperActions || version == DuelSearch::V0_8 || usesPlanningValue(version);
        if (tuningFlags && budget.sharedTree) throw std::runtime_error("共享树不支持自定义搜索参数。");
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
        // Older saves address the original legal move list by index. Only
        // replay the saved prefix that way, never advertise or search old moves.
        if (classicSteps > size) throw std::runtime_error("旧版行动步数超出存档长度。");
        for (int i = 0; i < size; ++i) {
            s.replayClassic6 = i < classicSteps;
            play(s, legalActions(s), history[i], log);
        }
        s.replayClassic6 = false;
        RootTrialStats stats;
        auto* report = reportStats && mode ? &stats : nullptr;
        const auto start = std::chrono::steady_clock::now();
        int choice=mode?choose_action(s,level,budget,version,report):-1;
        const auto elapsed = std::chrono::steady_clock::now() - start;
        if(mode==2 && choice>=0) play(s,legalActions(s),choice,log);
        const bool expandedCatalog = custom == 2 ||
            std::any_of(maps.begin(), maps.end(), [](int id){ return id > originalBoards; });
        snapshot(std::cout,s,log,choice,report,std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count(),
                 expandedCatalog ? boardCount : originalBoards);
    } catch (const std::exception& e) {
        std::cout << "{\"error\":";
        quoted(std::cout,e.what());
        std::cout << '}';
        return 1;
    }
}
