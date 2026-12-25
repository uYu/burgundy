// The public observation precedes the move. Search targets are stored separately.
#pragma once
#include "game.hpp"
#include "search.hpp"
#include <iomanip>
#include <ostream>
#include <sstream>

namespace burgundy::policy {

template<class Values, class Emit>
void array(std::ostream& out, const Values& values, Emit emit) {
    out << '[';
    bool comma = false;
    for (const auto& value : values) {
        if (comma) out << ',';
        emit(value);
        comma = true;
    }
    out << ']';
}

template<class Values>
void numbers(std::ostream& out, const Values& values) {
    array(out, values, [&](auto n) { out << int(n); });
}

// Accept only PublicState, so the bags and RNG cannot enter training inputs.
inline std::string observation(const PublicState& s, const std::vector<Action>& moves) {
    std::ostringstream out;
    auto tile = [&](const Tile& t) {
        out << '[' << int(t.color) << ',' << t.kind << ',' << t.count << ']';
    };
    out << R"({"state":{"active":)" << s.active << R"(,"phase":)" << s.phase
        << R"(,"round":)" << s.round << R"(,"expansions":)" << s.expansions
        << R"(,"effect":)" << int(s.effect) << R"(,"whiteDie":)" << s.whiteDie
        << R"(,"bought":)" << s.bought << R"(,"usedKnowledge6":)" << s.usedKnowledge6
        << R"(,"turnIndex":)" << s.turnIndex << R"(,"trackClock":)" << s.trackClock;
    out << R"(,"order":)"; numbers(out, s.order);
    out << R"(,"bonusClaims":)"; numbers(out, s.bonusClaims);
    out << R"(,"phaseGoods":)"; numbers(out, s.phaseGoods);
    out << R"(,"depots":)"; array(out, s.depots, [&](const auto& d) { array(out, d, tile); });
    out << R"(,"depotGoods":)"; array(out, s.depotGoods, [&](const auto& d) { numbers(out, d); });
    out << R"(,"players":)";
    array(out, s.players, [&](const Player& p) {
        out << R"({"map":)" << p.map << R"(,"score":)" << p.score << R"(,"workers":)" << p.workers
            << R"(,"silver":)" << p.silver << R"(,"ships":)" << p.ships << R"(,"trackTie":)" << p.trackTie;
        out << R"(,"dice":)"; numbers(out, p.dice);
        out << R"(,"used":)"; numbers(out, p.used);
        out << R"(,"goods":)"; numbers(out, p.goods);
        out << R"(,"sold":)"; numbers(out, p.sold);
        out << R"(,"bonuses":)"; numbers(out, p.bonuses);
        out << R"(,"knowledge":)"; numbers(out, p.knowledge);
        out << R"(,"storage":)"; array(out, p.storage, tile);
        out << R"(,"estate":)";
        array(out, p.estate, [&](const auto& t) { if (t) tile(*t); else out << "null"; });
        out << '}';
    });
    out << R"(},"actions":)";
    array(out, moves, [&](const Action& a) {
        numbers(out, std::array{int(a.kind), a.die, a.depot, a.tile, a.cell, a.discard,
                                a.good, a.mask, a.depot2, a.workers});
    });
    out << '}';
    return out.str();
}

// Offline readers only need observation(). Only collectors supply edge statistics.
template<class Stats>
inline void write(std::ostream& out, const std::string& inputs, int count, int choice, const Stats& stats) {
    const char* source = count == 1 ? "forced" : stats.rootEdges.empty() ? "solved" :
                         stats.rootEdges.size() == 1 ? "single" : "search";
    out << "root " << R"({"inputs":)" << inputs << R"(,"source":")" << source
        << R"(","choice":)" << choice << R"(,"uct":)" << stats.shortChoice
        << R"(,"challenger":)" << stats.challenger << R"(,"pairs":)" << stats.pairedWorlds
        << R"(,"gained":)" << stats.winsGained << R"(,"lost":)" << stats.winsLost;
    out << R"(,"representatives":)"; numbers(out, stats.representatives);
    out << R"(,"edges":)" << std::setprecision(17);
    array(out, stats.rootEdges, [&](const auto& e) {
        out << '[' << e.legalIndex << ',' << e.visits << ',' << e.total << ']';
    });
    out << "}" << '\n';
}
} // namespace burgundy::policy
