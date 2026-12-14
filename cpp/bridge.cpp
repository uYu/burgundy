#include "game.hpp"
#include "search.hpp"
#include <algorithm>
#include <charconv>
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
constexpr const char* kinds[] = {"take","place","sell","workers","buy","collect","skip","end"};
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
void snapshot(ostream& o, const State& s, const std::vector<Entry>& log, int choice) {
    o << "{\"choice\":" << choice << ",\"phase\":" << s.phase << ",\"round\":" << s.round << ",\"active\":" << s.active
      << ",\"finished\":" << (s.finished?"true":"false") << ",\"bought\":" << s.bought << ",\"effect\":" << int(s.effect) << ",\"white\":" << s.whiteDie;
    o << ",\"order\":"; numbers(o,s.order);
    o << ",\"track\":"; numbers(o,trackOrder(s));
    o << ",\"phaseGoods\":"; numbers(o,s.phaseGoods);
    o << ",\"ranking\":"; numbers(o,ranking(s));
    o << ",\"boards\":[";
    for (int map=1; map<=9; ++map) {
        if (map>1) o << ',';
        array(o,board(map),[&](const Cell& c){ o << '[' << c.q << ',' << c.r << ',' << c.die << ',' << int(c.color) << ']'; });
    }
    o << ']';
    o << ",\"players\":"; array(o,s.players,[&](const Player& p){ player(o,p); });
    o << ",\"depots\":"; array(o,s.depots,[&](const auto& d){ array(o,d,[&](const Tile& t){tile(o,t);}); });
    o << ",\"depotGoods\":"; array(o,s.depotGoods,[&](const auto& g){ numbers(o,g); });
    o << ",\"actions\":"; array(o,legalActions(s),[&](const Action& a){ action(o,s,a); });
    o << ",\"log\":"; array(o,log,[&](const Entry& e){ o << '[' << e.seat << ',' << e.phase << ',' << e.round << ',' << e.gain << ','; quoted(o,e.label); o << ']'; });
    o << '}';
}
}

int main(int argc, char** argv) {
    try {
        MctsBudget budget;
        DuelSearch version = defaultDuelSearch;
        bool timeSpecified = false;
        for (int i = 1; i < argc; i += 2) {
            if (i + 1 == argc) throw std::runtime_error("缺少搜索参数值。");
            const std::string_view option(argv[i]), limit(argv[i + 1]);
            if (option == "--duel-search") {
                if (limit == "v1") version = DuelSearch::V1;
                else if (limit == "v2") version = DuelSearch::V2;
                else if (limit == "v3") version = DuelSearch::V3;
                else if (limit == "v0.4" || limit == "v4") version = DuelSearch::V0_4;
                else if (limit == "v0.5") version = DuelSearch::V0_5;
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
        std::vector<int> history(size), maps, castles;
        for(int& index : history)
            if(!(std::cin>>index)) throw std::runtime_error("存档不完整。");
        int custom = 0;
        if(std::cin >> custom && custom == 1) {
            maps.resize(count); castles.resize(count);
            for(int& id : maps)
                if(!(std::cin >> id) || id<1 || id>9) throw std::runtime_error("公国编号无效。");
            for(int& cell : castles)
                if(!(std::cin >> cell) || cell < (count == 2 ? -2 : -1) || cell >= 37)
                    throw std::runtime_error("城堡位置无效。");
            // Resolve automatic sites before creating the live game, once per map.
            std::array<int, 10> sites;
            sites.fill(-1);
            for (int i = 0; i < count; ++i) {
                if (castles[i] != -2) continue;
                int& site = sites[maps[i]];
                if (site == -1) site = searchStartingCastle(maps[i]);
                castles[i] = site;
            }
        }
        State s=newGame(count,seed,maps,castles);
        std::vector<Entry> log;
        for(int index : history) play(s,legalActions(s),index,log);
        int choice=mode?choose_action(s,level,budget,version):-1;
        if(mode==2 && choice>=0) play(s,legalActions(s),choice,log);
        snapshot(std::cout,s,log,choice);
    } catch (const std::exception& e) {
        std::cout << "{\"error\":";
        quoted(std::cout,e.what());
        std::cout << '}';
        return 1;
    }
}
