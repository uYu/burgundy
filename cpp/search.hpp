#pragma once
#include <array>
#include <chrono>
#include <limits>
#include <vector>

namespace burgundy {

struct State;
struct Action;

// Optional depth probes for two-player search. Keep sampling and evaluation
// policy fixed while varying only the tree and final evaluation horizons.
enum class DuelHorizon { Default, Tree4, PhaseEnd, Six };
enum class DuelFinale { Default, Margin, WinReview };
enum class FutureTurns { Off, Standard, Layered, Adaptive };
enum class TurnPace { Default, Fast, Every32, Every64, All };
enum class TurnScope { All, FirstTurn, NextRound };
inline constexpr bool layeredTurns(FutureTurns mode) {
    return mode == FutureTurns::Layered || mode == FutureTurns::Adaptive;
}

// Deeper action trees only. Keep root coverage and its UCT constant fixed.
struct DuelTuning {
    int widthPercent = 100;
    int explorationPercent = 100;
    int minReveals = 8;
    int freshEvery = 4;

    bool valid() const {
        return widthPercent >= 10 && widthPercent <= 200 &&
               explorationPercent >= 10 && explorationPercent <= 200 &&
               minReveals >= 1 && minReveals <= 64 && freshEvery >= 2 && freshEvery <= 16;
    }
};

struct MctsBudget {
    std::chrono::milliseconds time{1000};
    int maxSimulations = std::numeric_limits<int>::max();
    DuelHorizon horizon = DuelHorizon::Default;
    bool fullTurns = false; // v0.4 only, choose one complete turn per tree edge
    bool deepActions = false; // v0.4 only, concentrate visits below the root
    bool deeperActions = false; // also search multiple replies to sampled reveals
    DuelTuning tuning{};
    bool checkLastTurn = false; // F120 experiment: compare extra lines in the final rollout turn
    DuelFinale finale = DuelFinale::Default; // F120, only during phase five
    FutureTurns futureTurns = FutureTurns::Off; // CatBoost: individual actions until next roll
    bool lastRoll = false; // CatBoost: compare leading lines over distinct final dice outcomes
    bool pureMcts = false; // CatBoost: per-action UCT, fresh samples and one leaf evaluation
    int turnBeam = 4; // Fixed layered beam, independent of how fast UCT admits plans
    TurnPace turnPace = TurnPace::Default;
    TurnScope turnScope = TurnScope::All; // Applies to both beam generation and UCT admission
    bool sharedTree = false; // Four workers, one action tree for a CatBoost duel
};

// Baseline in victory points for the learned residual and its training labels.
double heuristicPlayerValue(const State& state, int seat);

// Seat 0 minus seat 1, using the long-range estimate at a fresh round.
double planningMargin(const State& state);
// Advanced duel projection, including the active CatBoost model, for audits.
double catBoostMargin(State state);

// Versions apply only to two-player difficulty 2. Paired games specify both versions.
enum class DuelSearch { V1, V2, V3, V0_4, V0_5, V0_6, V0_7, V0_8, V0_9, CatBoost };
inline constexpr bool usesPlanningValue(DuelSearch version) {
    return version == DuelSearch::V0_9 || version == DuelSearch::CatBoost;
}
inline constexpr DuelSearch defaultDuelSearch = DuelSearch::CatBoost;

// Public-seeded worlds for external policy probes. Equal sample numbers use common draws.
State publicSearchWorld(const State& state, unsigned sample);
int heuristicFirstAction(const State& state, const std::vector<Action>& legal,
                         DuelSearch version = DuelSearch::V1);
std::vector<int> heuristicActionOrder(const State& state, const std::vector<Action>& legal);
struct RootTrialStats {
    std::vector<int> perWorker;
    int collisions = 0;
    int candidates = 0;
    int trialVisits = 0;
    int simulations = 0;
    int shortChoice = -1;
    int finalists = 0;
    int pairedWorlds = 0;
    int challenger = -1, winsGained = 0, winsLost = 0;
    int lastRollCases = 0, lastRollWeight = 0;
    std::vector<int> lastRollChoices, lastRollWins;
    // Tree actions include the selected root move, excluding all rollout moves.
    long long treeActions = 0;
    long long branchingDecisions = 0; // node has at least two distinct edges
    int maxTreeDepth = 0;
    int opponentPaths = 0;
    int nextRoundPaths = 0;
    int reusedReveals = 0; // counts all replayed reveals, possibly several per path
    int reusedProjections = 0; // repeated public positions at the short evaluation checkpoint
    int firstReplays = 0; // replays at the first boundary only
    int rootMoves = 0, rootVisited = 0;
    int nextRoundCompared = 0; // finished next round, both revisited a move after trying alternatives
    // Adaptive turns only, by beam width 4/8/16/32. Leaders count widened
    // nodes by the tier that first introduced their most visited line.
    std::array<int, 4> turnBeamNodes{}, turnBeamAdded{}, turnBeamTried{}, turnBeamLeaders{};
    // Fixed beams only. Count explicitly selected plans beyond ranks 4 and 8.
    std::array<int, 2> turnExtraNodes{}, turnExtraTried{}, turnExtraLeaders{};
    // Number of expanded fixed beams wider than four: first turn, reply, later rounds.
    std::array<int, 3> wideTurnNodes{};
    // Bucket d counts simulations with d tree actions after the first reveal.
    // Classify their first action separately from subsequent exploration.
    std::vector<int> nextRoundDepthCounts;
    int nextRoundForced = 0;
    int nextRoundNewMoves = 0;
    int thirdRoundPaths = 0;
    int thirdRoundCompared = 0, fourthRoundPaths = 0, fourthRoundCompared = 0;
    int fifthRoundPaths = 0, sixthRoundPaths = 0;
    int treePhaseEnds = 0;
    int simulatedPhaseEnds = 0;
    int lastTurnChecks = 0, lastTurnImprovements = 0;
    // Same unit for action and turn trees: only count actual turn boundaries
    // crossed inside the tree, including automatic ends and initiative changes.
    std::vector<int> turnDepthCounts;
    std::vector<int> nextRoundTurnDepthCounts;
    int opponentTurnPaths = 0;
    std::vector<int> turnPlan; // legal indices for replaying the winning root line
};
int guidedRootSearch(const State& state, MctsBudget budget,
                     std::chrono::steady_clock::time_point started, const std::vector<int>& priority,
                     int trialsPerMove = 0, RootTrialStats* stats = nullptr);

// Optional root visit targets for distilling the two-player heuristic search.
// Priors use legal move indices; zero denotes an alias of a represented action.
int rootPuctSearch(const State& state, MctsBudget budget, std::chrono::steady_clock::time_point start,
                   const std::vector<double>& priors, double exploration, std::vector<int>& visits);
int teacherAction(const State& state, MctsBudget budget, std::vector<int>& visits);

// Return an index into legalActions(state), or -1 for a finished game.
// 0 beginner, 1 intermediate, 2 advanced. Offline duels also support 3/4 (value net).
int choose_action(const State& state, int difficulty = 1, MctsBudget budget = {},
                  DuelSearch version = defaultDuelSearch, RootTrialStats* stats = nullptr);

} // namespace burgundy
