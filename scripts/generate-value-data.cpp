#include "game.hpp"
#include "search.hpp"
#include "value_model.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <limits>
#include <random>
#include <stdexcept>
#include <string>
#include <tuple>

using namespace burgundy;

// Training links the original rule-based teachers, even when there is no
// candidate weight file yet. Fail if a teacher ever calls the learned head.
#ifndef BURGUNDY_TRAIN_WITH_STUDENT
double burgundy::predictedFinalMargin(const State&, int) {
    throw std::logic_error("The self-play teacher must not use candidate weights");
}
#endif

namespace {

struct Position {
    int phase;
    std::array<float, 2> secured;
    std::array<float, 2> handcrafted;
    std::array<ValueFeatures, 2> players;
};

// Rows stay paired by position so training can supervise both scores and their
// difference. The header identifies the number of features in each seat's row.
template<class T>
void writeValues(std::ofstream& file, const T* values, std::size_t count) {
    file.write(reinterpret_cast<const char*>(values), sizeof(T) * count);
}

void writePreference(std::ofstream& pairs, const State& chosen, const State& other, int seat) {
    const auto lead = [seat](const State& state) {
        return heuristicPlayerValue(state, seat) - heuristicPlayerValue(state, 1 - seat);
    };
    const float gap = static_cast<float>(lead(chosen) - lead(other));
    writeValues(pairs, &gap, 1);
    for (const State* state : {&chosen, &other}) {
        for (const int player : {seat, 1 - seat}) {
            auto features = valueFeatures(*state, player);
            writeValues(pairs, features.data(), features.size());
        }
    }
}

// Search's preferred move versus a strong rival and, where possible, a rival
// of a different kind. All three afterstates share the same public observation.
void collectPreferences(const State& s, const std::vector<Action>& moves, int choice,
                        std::ofstream& pairs) {
    State chosen = s;
    apply(chosen, moves[choice]);
    auto comparable = [&](const State& next) {
        return !next.finished && next.round == s.round && next.phase == s.phase;
    };
    if (!comparable(chosen)) return;
    const auto identity = [&](const Action& a) {
        const int face = a.die < 0 ? -1 : s.players[s.active].dice[a.die];
        return std::make_tuple(a.kind, face, a.depot, a.tile, a.cell, a.discard, a.good, a.mask, a.depot2);
    };
    int best = -1, otherKind = -1;
    std::vector<double> leads(moves.size());
    for (int i = 0; i < static_cast<int>(moves.size()); ++i) {
        if (identity(moves[i]) == identity(moves[choice])) continue;
        State next = s;
        apply(next, moves[i]);
        if (!comparable(next)) continue;
        leads[i] = heuristicPlayerValue(next, s.active) - heuristicPlayerValue(next, 1 - s.active);
        if (best < 0 || leads[i] > leads[best]) best = i;
        if (moves[i].kind != moves[choice].kind && (otherKind < 0 || leads[i] > leads[otherKind]))
            otherKind = i;
    }
    if (best < 0) return;
    State next = s;
    apply(next, moves[best]);
    writePreference(pairs, chosen, next, s.active);
    if (otherKind >= 0 && otherKind != best) {
        next = s;
        apply(next, moves[otherKind]);
        writePreference(pairs, chosen, next, s.active);
    }
}

void generate(std::uint32_t seed, std::ofstream& file, std::ofstream& pairs,
              int teacherSimulations, bool longRun, bool useStudent) {
    // Policy and sampling randomness are independent of the rules' dice stream.
    std::mt19937 policy(seed ^ 0x9e3779b9U);
    std::mt19937 sampler(seed ^ 0x682fb356U);
    std::mt19937 preferenceSampler(seed ^ 0xb9c02711U);
    std::vector<int> maps{1, 1};
    if (policy() % 2 == 0) {
        for (int& map : maps) map = 1 + policy() % 9;
    }
    State state = newGame(2, seed, maps);
    const bool searchTeacher = policy() % 4 == 0;
    const bool exploratory = policy() % 2 == 0;
    const MctsBudget budget{std::chrono::minutes(1), teacherSimulations};
    std::mt19937 matchup(seed ^ 0x6a09e667U);
    const int variant = useStudent ? static_cast<int>(matchup() % 8) : 0;
    // Three teacher-only games, four mixed games with randomized student
    // seat, and one student self-play game per eight games in expectation.
    const int studentSeats = variant < 3 ? 0 : variant == 7 ? 3 : 1 << (matchup() % 2);
    std::vector<Position> samples;
    int previousTurn = -1;
    for (int step = 0; !state.finished; ++step) {
        if (step > 600) throw std::runtime_error("Self-play failed to finish");
        const int turn = ((state.phase - 1) * 5 + state.round - 1) * 2 + state.turnIndex;
        // Include both turn boundaries and intermediate purchase/bonus choices.
        if (turn != previousTurn || sampler() % 4 == 0) {
            Position row{state.phase, {}, {}, {}};
            for (int seat = 0; seat < 2; ++seat) {
                row.secured[seat] = static_cast<float>(securedPoints(state, seat));
                row.handcrafted[seat] = static_cast<float>(heuristicPlayerValue(state, seat));
                row.players[seat] = valueFeatures(state, seat);
            }
            samples.push_back(row);
        }
        previousTurn = turn;
        const auto moves = legalActions(state);
        int index = 0;
        if (moves.size() > 1) {
            const unsigned draw = policy() % 100;
            if (exploratory && draw < 4) {
                index = static_cast<int>(policy() % moves.size());
            } else {
                const bool student = (studentSeats & (1 << state.active)) != 0;
                const int teacher = longRun ? (draw < 45 ? 1 : 2) : (searchTeacher && draw >= 52 ? 2 : 1);
                const int level = student ? 3 : exploratory && draw < 19 ? 0 : teacher;
                index = choose_action(state, level, budget, DuelSearch::V1);
                if (level > 0 && !student && preferenceSampler() % 4 == 0)
                    collectPreferences(state, moves, index, pairs);
            }
        }
        apply(state, moves.at(index));
    }
    for (std::size_t i = 0; i < samples.size(); ++i) {
        const auto& row = samples[i];
        const std::array<float, 8> label{
            static_cast<float>(row.phase),
            static_cast<float>(state.players[0].score), static_cast<float>(state.players[1].score),
            row.secured[0], row.secured[1], i == 0 ? 1.f : 0.f,
            row.handcrafted[0], row.handcrafted[1]};
        writeValues(file, label.data(), label.size());
        for (const auto& features : row.players) {
            writeValues(file, features.data(), features.size());
        }
    }
}

} // namespace

int main(int argc, char** argv) {
    try {
        if (argc != 4 && argc != 6)
            throw std::runtime_error("usage: generate-value-data FIRST_SEED GAMES OUTPUT [TEACHER_SIMULATIONS STUDENT_0_OR_1]");
        const int simulations = argc == 6 ? std::stoi(argv[4]) : 8;
        const int student = argc == 6 ? std::stoi(argv[5]) : 0;
        if (simulations < 1 || (student != 0 && student != 1))
            throw std::runtime_error("Invalid teacher or student selection");
#ifndef BURGUNDY_TRAIN_WITH_STUDENT
        if (student) throw std::runtime_error("No student model linked to this generator");
#endif
        const auto first = std::stoull(argv[1]), games = std::stoull(argv[2]);
        constexpr auto maxSeed = std::numeric_limits<std::uint32_t>::max();
        if (first > maxSeed || !games || games > maxSeed || first + games - 1 > maxSeed)
            throw std::runtime_error("Invalid game seed range");
        std::ofstream out(argv[3], std::ios::binary);
        out.exceptions(std::ios::failbit | std::ios::badbit);
        std::ofstream pairs(std::string(argv[3]) + ".pairs", std::ios::binary);
        pairs.exceptions(std::ios::failbit | std::ios::badbit);
        const std::array<std::uint32_t, 4> header{
            0x42564733U, static_cast<std::uint32_t>(ValueFeatures{}.size()),
            static_cast<std::uint32_t>(first), static_cast<std::uint32_t>(games)};
        writeValues(out, header.data(), header.size());
        writeValues(pairs, header.data(), header.size());
        for (std::uint64_t i = 0; i < games; ++i)
            generate(static_cast<std::uint32_t>(first + i), out, pairs, simulations, argc == 6, student != 0);
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
