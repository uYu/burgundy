#include "game.hpp"
#include "search.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <vector>

using namespace burgundy;

template<class Range>
void jsonNumbers(const Range& items) {
    std::cout << '[';
    bool first = true;
    for (const auto& item : items) {
        if (!first) std::cout << ',';
        std::cout << item;
        first = false;
    }
    std::cout << ']';
}

int main(int argc, char** argv) {
    try {
        if (argc != 4) throw std::runtime_error("Usage: value-arena SEED CANDIDATE_SEAT TIME_MS");
        const auto seed = std::stoull(argv[1]);
        const int candidateSeat = std::stoi(argv[2]), timeMs = std::stoi(argv[3]);
        if (seed > std::numeric_limits<std::uint32_t>::max() ||
            (candidateSeat != 0 && candidateSeat != 1) || timeMs <= 0)
            throw std::runtime_error("Invalid arena parameters");
        State state = newGame(2, seed);
        MctsBudget budget;
        budget.time = std::chrono::milliseconds(timeMs); // No fixed simulation cap.
        std::vector<int> history;
        std::array<std::array<int, 2>, 25> rounds{};
        std::array<bool, 25> seen{};
        std::array<std::array<int, 8>, 2> kinds{};
        std::array<std::vector<double>, 2> timings;
        while (!state.finished) {
            if (history.size() >= 800) throw std::runtime_error("Game did not finish");
            const int round = (state.phase - 1) * 5 + state.round - 1;
            const int role = state.active == candidateSeat ? 0 : 1;
            const auto legal = legalActions(state);
            const auto start = std::chrono::steady_clock::now();
            const int choice = choose_action(state, role == 0 ? 3 : 2, budget, DuelSearch::V1);
            const double ms = std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - start).count();
            if (choice < 0 || choice >= static_cast<int>(legal.size()))
                throw std::runtime_error("Engine selected an illegal action");
            ++kinds[role].at(static_cast<int>(legal[choice].kind));
            timings[role].push_back(ms);
            history.push_back(choice);
            apply(state, legal[choice]);
            seen.at(round) = true;
            rounds.at(round) = {state.players[candidateSeat].score, state.players[1 - candidateSeat].score};
        }
        if (!std::all_of(seen.begin(), seen.end(), [](bool present) { return present; }))
            throw std::runtime_error("Missing round in score history");
        std::cout << std::fixed << std::setprecision(6)
                  << "{\"seed\":" << seed << ",\"candidate_seat\":" << candidateSeat
                  << ",\"winner\":" << (ranking(state).front() == candidateSeat ? 0 : 1)
                  << ",\"scores\":";
        jsonNumbers(rounds.back());
        std::cout << ",\"round_scores\":[";
        for (size_t i = 0; i < rounds.size(); ++i) {
            if (i) std::cout << ',';
            jsonNumbers(rounds[i]);
        }
        std::cout << "],\"action_counts\":[";
        jsonNumbers(kinds[0]); std::cout << ','; jsonNumbers(kinds[1]);
        std::cout << "],\"search_ms\":[";
        jsonNumbers(timings[0]); std::cout << ','; jsonNumbers(timings[1]);
        std::cout << "],\"history\":";
        jsonNumbers(history);
        std::cout << "}\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
