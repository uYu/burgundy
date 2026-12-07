#pragma once
#include <chrono>
#include <limits>
#include <vector>

namespace burgundy {

struct State;

struct MctsBudget {
    std::chrono::milliseconds time{1000};
    int maxSimulations = std::numeric_limits<int>::max();
};

// Baseline in victory points for the learned residual and its training labels.
double heuristicPlayerValue(const State& state, int seat);

// Optional root visit targets for distilling the two-player heuristic search.
int teacherAction(const State& state, MctsBudget budget, std::vector<int>& visits);

// Return an index into legalActions(state), or -1 for a finished game.
// 0 casual, 1 tactical, 2 ISMCTS; two-player only: 3 value net, 4 ISMCTS with a value net.
int choose_action(const State& state, int difficulty = 1, MctsBudget budget = {});

} // namespace burgundy
