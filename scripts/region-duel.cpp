#include "duel_tree.hpp"
#include "search.hpp"
#include <chrono>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string>

using namespace burgundy;
static_assert(ability_weights::inputSize == 125);
#ifdef BURGUNDY_REFIT_DUEL
static_assert(duel_weights::inputSize == 125);
#else
static_assert(duel_weights::inputSize == 143);
#endif

namespace {
#ifdef BURGUNDY_DEPTH_DUEL
// Both seats use the production model, with separate search policies.
constexpr bool searchOnly = true;
constexpr bool tuneTree = BURGUNDY_DEPTH_DUEL == 2 || BURGUNDY_DEPTH_DUEL == 3;
constexpr bool turnSearch = BURGUNDY_DEPTH_DUEL == 1 || BURGUNDY_DEPTH_DUEL == 3;
#else
constexpr bool searchOnly = false;
#endif

void check(bool condition) {
    if (!condition) throw std::runtime_error("invalid match or replay");
}

void verify() {
    std::cout << std::setprecision(17);
    unsigned seed;
    int mask, a, b, x, y, n;
    while (std::cin >> seed >> mask >> a >> b >> x >> y >> n) {
        State s = newGame(2, seed, {a,b}, {x,y}, mask);
        int round = 0;
        for (int i = 0; i < n; ++i) {
            const int r = 5 * (s.phase - 1) + s.round;
            if (round != r) {
                ++round;
                check(round == r);
                s.abilityModel = false;
                std::cout << catBoostMargin(s) << ' ';
                s.abilityModel = !searchOnly;
                std::cout << catBoostMargin(s) << '\n';
            }
            int choice;
            check(bool(std::cin >> choice));
            burgundy::apply(s, legalActions(s).at(choice));
        }
        check(s.finished && round == 25);
        std::cout << s.players[0].score << ' ' << s.players[1].score << '\n';
    }
}

void play(unsigned seed, int mFirst, int mSecond, int mask, int candidateSeat, int ms, int simulations,
          int opponentMs) {
    check((mask == 0 || mask == 3) && (candidateSeat == 0 || candidateSeat == 1) && ms > 0);
    const int first = newGame(2, seed, {mFirst,mSecond}, {-2,-2}, mask).active;
    const std::vector<int> maps{first ? mSecond : mFirst, first ? mFirst : mSecond};
    const std::vector<int> castles{expertCastleStarts(maps[0])[first], expertCastleStarts(maps[1])[1-first]};
    State s = newGame(2, seed, maps, castles, mask);
    check(s.active == first);
    std::cout << "start " << first << ' ' << maps[0] << ' ' << maps[1] << ' '
              << castles[0] << ' ' << castles[1] << std::endl;
    MctsBudget budget;
    budget.time = std::chrono::milliseconds(ms);
    check(simulations >= 0 && opponentMs > 0 && (!simulations || ms == opponentMs));
    if (simulations) budget.maxSimulations = simulations;
    std::vector<int> history;
    while (!s.finished) {
        const int seat = s.active;
        // Select the root player's evaluator once, including all opponent rollouts.
        s.abilityModel = !searchOnly && seat != candidateSeat;
        auto current = budget;
        if (seat != candidateSeat) current.time = std::chrono::milliseconds(opponentMs);
#ifdef BURGUNDY_DEPTH_DUEL
        if (BURGUNDY_DEPTH_DUEL >= 6 && BURGUNDY_DEPTH_DUEL <= 10) {
            current.futureTurns = FutureTurns::Layered;
            current.lastRoll = true;
            if (BURGUNDY_DEPTH_DUEL == 9 || BURGUNDY_DEPTH_DUEL == 10) {
                // Both profiles face the same first-turn-only width-eight opponent.
                current.turnBeam = BURGUNDY_DEPTH_DUEL == 9 && seat == candidateSeat ? 16 : 8;
                current.turnPace = TurnPace::All;
                current.turnScope = BURGUNDY_DEPTH_DUEL == 10 && seat == candidateSeat
                    ? TurnScope::NextRound : TurnScope::FirstTurn;
            } else if (seat == candidateSeat) {
                current.turnBeam = 8;
                if (BURGUNDY_DEPTH_DUEL >= 7) current.turnPace = TurnPace::All;
                if (BURGUNDY_DEPTH_DUEL == 8) current.turnScope = TurnScope::FirstTurn;
            } else {
                check(current.turnPace == TurnPace::Default && current.turnBeam == 4 && current.turnScope == TurnScope::All);
            }
        } else if (seat == candidateSeat) {
            if (tuneTree) current.tuning = {60, 80, 4, 6};
            if (turnSearch) current.futureTurns = FutureTurns::Standard;
            if (BURGUNDY_DEPTH_DUEL == 4) current.futureTurns = FutureTurns::Layered;
            if (BURGUNDY_DEPTH_DUEL == 5) current.pureMcts = true;
        } else if (BURGUNDY_DEPTH_DUEL == 5) {
            current.futureTurns = FutureTurns::Layered;
            current.lastRoll = true;
        }
#endif
        RootTrialStats stats;
        const int round = 5 * (s.phase - 1) + s.round;
        const auto started = std::chrono::steady_clock::now();
        const int choice = choose_action(s, 2, current, DuelSearch::CatBoost, &stats);
        const auto us = std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - started).count();
        if (simulations && stats.simulations && stats.simulations != simulations)
            throw std::runtime_error("incomplete fixed simulation budget");
        check(history.size() < 2000 && choice >= 0);
        const auto action = legalActions(s).at(choice);
        ActionReport report;
        burgundy::apply(s, action, &report);
        history.push_back(choice);
        std::cout << "step " << choice << ' ' << seat << ' ' << stats.simulations << ' ' << us
                  << ' ' << round << ' ' << s.players[0].score << ' ' << s.players[1].score
                  << ' ' << report.points.region << ' ' << report.points.phaseBonus
                  << ' ' << report.points.colorBonus;
        if (searchOnly)
            std::cout << ' ' << stats.treeActions << ' ' << stats.nextRoundCompared
                      << ' ' << stats.thirdRoundPaths << ' ' << stats.thirdRoundCompared
                      << ' ' << stats.fourthRoundPaths << ' ' << stats.rootMoves << ' ' << stats.rootVisited
                      << ' ' << stats.fourthRoundCompared;
#if defined(BURGUNDY_DEPTH_DUEL) && BURGUNDY_DEPTH_DUEL >= 7 && BURGUNDY_DEPTH_DUEL <= 10
        if (BURGUNDY_DEPTH_DUEL >= 8) {
            check(stats.wideTurnNodes[2] == 0);
            check((BURGUNDY_DEPTH_DUEL == 10 && seat == candidateSeat) || stats.wideTurnNodes[1] == 0);
            check(current.turnBeam > 4 || stats.wideTurnNodes[0] == 0);
            check(current.turnBeam == 16 || stats.turnExtraTried[1] == 0);
        }
        for (int i = 0; i < (BURGUNDY_DEPTH_DUEL == 9 ? 2 : 1); ++i)
            std::cout << ' ' << stats.turnExtraNodes[i] << ' ' << stats.turnExtraTried[i]
                      << ' ' << stats.turnExtraLeaders[i];
        if (BURGUNDY_DEPTH_DUEL == 10)
            for (int count : stats.wideTurnNodes) std::cout << ' ' << count;
#endif
        std::cout << std::endl;
    }
    State replay = newGame(2, seed, maps, castles, mask);
    int round = 0;
    for (int choice : history) {
        const int r = 5 * (replay.phase - 1) + replay.round;
        if (r != round) { ++round; check(round == r); }
        burgundy::apply(replay, legalActions(replay).at(choice));
    }
    check(replay.finished && round == 25 && ranking(s) == ranking(replay) &&
          s.players[0].score == replay.players[0].score && s.players[1].score == replay.players[1].score);
    std::cout << "done " << ranking(s)[0] << std::endl;
}
}

int main(int argc, char** argv) try {
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);
    if (argc == 2 && std::string(argv[1]) == "--verify") verify();
    else {
        check(argc == 7 || argc == 8 || argc == 9);
        play(std::stoul(argv[1]), std::stoi(argv[2]), std::stoi(argv[3]),
             std::stoi(argv[4]), std::stoi(argv[5]), std::stoi(argv[6]),
             argc >= 8 ? std::stoi(argv[7]) : 0, std::stoi(argv[argc == 9 ? 8 : 6]));
    }
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
