// Replay the engine's legal move indices. Only the first public state of
// each round is evaluated, matching the checkpoints used by duel search.
#include "game.hpp"
#include "search.hpp"
#include "value_model.hpp"
#ifdef BURGUNDY_ABILITY_DATA
#include "ability_features.hpp"
#endif
#ifdef BURGUNDY_VERIFY_TREE
#include "duel_tree.hpp"
#endif

#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>

using namespace burgundy;

// Link only the public feature extractor and the planning heuristic.
double burgundy::predictedFinalMargin(const State&, int) {
    throw std::logic_error("unexpected learned value call during replay");
}

int main(int argc, char** argv) {
    std::ios::sync_with_stdio(false);
    int game = 0;
    try {
#ifdef BURGUNDY_ABILITY_DATA
        if (argc == 2 && std::string(argv[1]) == "--names") {
            for (const std::string prefix : {"active_", "hand_", "offer_"}) {
                const int n = prefix == "active_" ? abilities::OngoingCount : abilities::Count;
                for (int i = 0; i < n; ++i) std::cout << prefix << abilities::names[i] << '\n';
            }
            return 0;
        }
#endif
        // A single requested round can be scored on an unfinished replay.
        const int requested = argc == 2 ? std::stoi(argv[1]) : 0;
        if (argc > 2 || (argc == 2 && (requested < 1 || requested > 25)))
            throw std::runtime_error("expected round 1..25");
        std::string line;
        while (std::getline(std::cin, line)) {
            ++game;
            std::istringstream record(line);
            std::uint32_t seed;
            int map, a, b, steps;
            if (!(record >> seed >> map >> a >> b >> steps))
                throw std::runtime_error("invalid replay header");
            // -2 marks the saved prefix played under the old knowledge 6
            // rule. -1 supplies a second board and expansion mask.
            int other = map, expansions = 0, classicSteps = 0;
            if (steps == -2 && !(record >> classicSteps >> steps))
                throw std::runtime_error("missing classic replay length");
            if (steps == -1 && !(record >> other >> expansions >> steps))
                throw std::runtime_error("missing expanded replay header");
            if (map < 1 || map > boardCount || other < 1 || other > boardCount ||
                (expansions != 0 && expansions != (NewTiles | WhiteCastles)) ||
                a < -2 || a >= 37 || b < -2 || b >= 37 || steps < 0 || steps > 2000 ||
                classicSteps < 0 || classicSteps > steps)
                throw std::runtime_error("invalid replay configuration");
            State s = newGame(2, seed, {map, other}, {a, b}, expansions);
            int round = 0;
            std::ostringstream rows;
            rows << std::setprecision(10);
            int step = 0;
            for (; !s.finished; ++step) {
                s.replayClassic6 = step < classicSteps;
                const int current = 5 * (s.phase - 1) + s.round;
                const bool start = current != round;
                if (start) {
                    if (current != round + 1) throw std::runtime_error("missing round");
                    round = current;
                }
                if (start && (!requested || round == requested)) {
#ifdef BURGUNDY_VERIFY_TREE
                    const double planning = planningMargin(s);
                    rows << std::setprecision(17) << planning + duelTreeCorrection(s, planning) << '\n';
#else
                    const auto left = valueFeatures(s, 0), right = valueFeatures(s, 1);
                    rows << round << ' ' << planningMargin(s)
                         << ' ' << securedPoints(s, 0) - securedPoints(s, 1);
                    for (size_t j = 0; j < left.size(); ++j) rows << ' ' << left[j] - right[j];
#ifdef BURGUNDY_ABILITY_DATA
                    const auto a0 = abilities::extract(s, 0), a1 = abilities::extract(s, 1);
                    for (size_t j = 0; j < a0.size(); ++j) rows << ' ' << a0[j] - a1[j];
#endif
                    rows << '\n';
#endif
                    if (requested) {
                        std::cout << rows.str();
                        return 0;
                    }
                }
                int action;
                if (step == steps || !(record >> action)) throw std::runtime_error("incomplete history");
                burgundy::apply(s, legalActions(s).at(action));
            }
            std::string extra;
            if (requested || step != steps || (record >> extra) || round != 25)
                throw std::runtime_error("expected a complete game");
            // Keep the outcome out of feature construction, even in the input.
            std::cout << s.players[0].score << ' ' << s.players[1].score << '\n' << rows.str();
        }
    } catch (const std::exception& e) {
        std::cerr << "Game " << game << ": " << e.what() << '\n';
        return 1;
    }
}
