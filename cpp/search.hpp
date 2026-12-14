#pragma once
#include <chrono>
#include <limits>
#include <vector>

namespace burgundy {

struct State;
struct Action;

struct MctsBudget {
    std::chrono::milliseconds time{1000};
    int maxSimulations = std::numeric_limits<int>::max();
};

// Baseline in victory points for the learned residual and its training labels.
double heuristicPlayerValue(const State& state, int seat);

// Public-seeded worlds for external policy probes. Equal sample numbers use common draws.
State publicSearchWorld(const State& state, unsigned sample);
int heuristicFirstAction(const State& state, const std::vector<Action>& legal);
std::vector<int> heuristicActionOrder(const State& state, const std::vector<Action>& legal);
struct RootTrialStats {
    int candidates = 0;
    int trialVisits = 0;
    int simulations = 0;
    int shortChoice = -1;
    int finalists = 0;
    int pairedWorlds = 0;
};
int guidedRootSearch(const State& state, MctsBudget budget,
                     std::chrono::steady_clock::time_point started, const std::vector<int>& priority,
                     int trialsPerMove = 0, RootTrialStats* stats = nullptr);

// Optional root visit targets for distilling the two-player heuristic search.
// Priors use legal move indices; zero denotes an alias of a represented action.
int rootPuctSearch(const State& state, MctsBudget budget, std::chrono::steady_clock::time_point start,
                   const std::vector<double>& priors, double exploration, std::vector<int>& visits);
int teacherAction(const State& state, MctsBudget budget, std::vector<int>& visits);

// Versions apply only to two-player difficulty 2. Keep the baseline for paired games.
enum class DuelSearch { V1, V2, V3, V0_4, V0_5 };
inline constexpr DuelSearch defaultDuelSearch = DuelSearch::V0_4;

// Evaluates the legal starting cells on independent, paired two-player openings.
int searchStartingCastle(int map);

// Return an index into legalActions(state), or -1 for a finished game.
// 0 casual, 1 tactical, 2 ISMCTS; two-player only: 3 value net, 4 ISMCTS with a value net.
int choose_action(const State& state, int difficulty = 1, MctsBudget budget = {},
                  DuelSearch version = defaultDuelSearch, RootTrialStats* stats = nullptr);

} // namespace burgundy
