#include "game.hpp"
#include "search.hpp"
#include "value_model.hpp"
#include "../scripts/graph-effects.hpp"
#include "../scripts/graph-branches.hpp"
#include "../scripts/graph-mobility.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <iostream>
#include <numeric>
#include <stdexcept>
#include <string>

using namespace burgundy;

namespace {

// Equal sample counts keep tactical and hidden-information comparisons reproducible.
constexpr MctsBudget regressionBudget{std::chrono::seconds(30), 96};

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

template <class Predicate>
Action requireAction(const State& s, Predicate predicate) {
    const auto legal = legalActions(s);
    const auto found = std::find_if(legal.begin(), legal.end(), predicate);
    if (found == legal.end()) throw std::runtime_error("Expected action is missing");
    return *found;
}

template <class Predicate>
bool hasAction(const State& s, Predicate predicate) {
    const auto actions = legalActions(s);
    return std::any_of(actions.begin(), actions.end(), predicate);
}

void checkInitialState(int count) {
    const State s = newGame(count, 104);
    check(s.phase == 1 && s.round == 1 && !s.finished, "Wrong initial phase");
    check(static_cast<int>(s.players.size()) == count, "Wrong number of estates");
    check(s.order.size() == s.players.size() && s.active == s.order.front(), "Wrong opening order");
    for (int pos = 0; pos < count; ++pos) {
        const Player& p = s.players[s.order[pos]];
        check(p.workers == pos + 1 && p.silver == 1 && p.score == 0, "Wrong initial resources");
        check(std::accumulate(p.goods.begin(), p.goods.end(), 0) == 3, "Wrong opening goods");
        check(std::count_if(p.estate.begin(), p.estate.end(), [](const auto& t) { return t.has_value(); }) == 1,
              "Wrong starting tile count");
        for (int i = 0; i < 37; ++i) if (p.estate[i])
            check(p.estate[i]->color == Color::Castle && board()[i].q == 0 && board()[i].r == 0 && board()[i].die == 6,
                  "Starting castle is on the wrong hex");
    }
    for (int d = 0; d < 6; ++d) check(static_cast<int>(s.depots[d].size()) == count, "Wrong depot size");
    check(static_cast<int>(s.depots[6].size()) == 2 * count, "Wrong black depot size");
}

void diceAndStorage() {
    State s = newGame(2, 18);
    auto& p = s.players[s.active];
    p.dice = {1, 1};
    p.workers = 2;
    const auto take = [](int depot, int cost) { return [=](Action a) {
        return a.kind == Kind::Take && a.depot == depot && a.die >= 0 && a.workers == cost;
    }; };
    check(hasAction(s, take(5, 1)), "Worker cannot wrap from one to six");
    check(!hasAction(s, take(3, 2)), "Worker can cross too many die faces");
    p.knowledge[8] = true;
    check(hasAction(s, take(3, 2)), "Knowledge 8 should cover three steps with two workers");
    p.knowledge[12] = true;
    check(hasAction(s, take(5, 0)), "Knowledge 12 should allow a free depot adjustment");

    p.silver = 4;
    p.storage = {{Color::Mine}, {Color::Ship}, {Color::Castle}};
    const auto buy = requireAction(s, [](Action a) { return a.kind == Kind::Buy && a.depot == 6 && a.discard == 1; });
    apply(s, buy);
    check(s.bought && p.silver == 2 && p.storage.size() == 3 && !p.used[0] && !p.used[1],
          "A black purchase must replace storage without consuming dice");
    check(!hasAction(s, [](Action a) { return a.kind == Kind::Buy; }), "Second purchase offered in one turn");
}

void placeAndCollect() {
    State s = newGame(2, 101);
    auto& p = s.players[s.active];
    p.workers = 10;
    p.storage = {{Color::Building, Bank}, {Color::Ship}};
    int city = -1, adjacent = -1;
    for (int i = 0; i < 37 && city == -1; ++i) {
        if (board()[i].color != Color::Building || regions()[i].size() < 2) continue;
        for (int n : neighbors()[i]) if (board()[n].color == Color::Building) { city = i; adjacent = n; break; }
    }
    check(city != -1, "Missing multi-hex city");
    p.estate[adjacent] = Tile{Color::Building, Bank};
    const auto sameCity = [=](Action a) { return a.kind == Kind::Place && a.tile == 0 && a.cell == city; };
    check(!hasAction(s, sameCity), "A building type was allowed twice in one city");
    p.knowledge[1] = true;
    const int silver = p.silver;
    apply(s, requireAction(s, sameCity));
    check(p.silver == silver + 2 && p.estate[city]->kind == Bank, "Knowledge 1 or bank income failed");

    p.goods = {1, 1, 1, 0, 0, 0};
    p.knowledge[5] = true;
    for (auto& goods : s.depotGoods) goods.fill(0);
    s.depotGoods[0] = {2, 0, 0, 1, 0, 0};
    s.depotGoods[5] = {1, 0, 0, 0, 1, 0};
    s.effect = Effect::Ship;
    const auto both = requireAction(s, [](Action a) {
        return a.kind == Kind::Collect && ((a.depot == 0 && a.depot2 == 5) || (a.depot == 5 && a.depot2 == 0));
    });
    apply(s, both);
    check(p.goods[0] == 4 && p.goods[3] == 0 && p.goods[4] == 0 && s.depotGoods[0][3] == 1 && s.depotGoods[5][4] == 1,
          "Two-depot ship must leave goods that will not fit");
}

void chainsAndRegions() {
    State s = newGame(4, 53);
    Player& p = s.players[s.active];
    int targetCastle = -1, targetCity = -1;
    for (int i = 0; i < 37; ++i) {
        if (board()[i].color == Color::Castle && !p.estate[i]) targetCastle = i;
        if (board()[i].color == Color::Building) targetCity = i;
    }
    // Place a connected backdrop. Each target has an occupied neighbour and
    // the City Hall can explicitly choose the castle from reserve.
    for (int i = 0; i < 37; ++i) {
        if (i == targetCastle || i == targetCity) continue;
        const auto color = board()[i].color;
        p.estate[i] = Tile{color, color == Color::Building ? int(Bank) : 1, 2};
    }
    p.storage = {{Color::Building, CityHall}, {Color::Castle}};
    p.dice[0] = board()[targetCity].die;
    p.knowledge[3] = p.knowledge[4] = true;
    p.goods = {0, 0, 0, 0, 3, 0};
    const int actor = s.active;
    auto hall = requireAction(s, [=](Action a) {
        return a.kind == Kind::Place && a.die == 0 && a.cell == targetCity;
    });
    int freePlacements=0;
    publicBranches(s,hall,[&](const BranchKey& path,const State& after) {
        if (path[1]!=int(Kind::Place)) return;
        ++freePlacements;
        check(path[0]==targetCity && path[2]==tileFace({Color::Castle}) &&
              path[6]==targetCastle && path[7]==0 && after.effect==Effect::Castle,
              "City hall lost the binding between its free tile and actual estate site");
    });
    check(freePlacements==1, "Unexpected number of city hall settlement paths");
    auto forecast = actionFeatures(s, hall, endPoints(p).knowledge);
    check(forecast.hallOptions == 1 && forecast.bestHallScore > 0, "Missing city hall follow-up");
    State emptyReserve = s;
    emptyReserve.players[actor].storage.pop_back();
    auto empty = actionFeatures(emptyReserve, hall, endPoints(p).knowledge);
    check(empty.hallOptions == 0 && empty.bestHallScore == 0, "Phantom city hall follow-up");
    apply(s, hall);
    int afterHall = p.score;
    check(s.effect == Effect::CityHall, "City hall did not grant a free placement");
    apply(s, requireAction(s, [=](Action a) {
        return a.kind == Kind::Place && a.die == -1 && a.cell == targetCastle && a.workers == 0;
    }));
    check(p.score - afterHall == forecast.bestHallScore, "Incorrect city hall follow-up points");
    check(s.effect == Effect::Castle, "Free castle placement did not chain its extra action");
    const int score = p.score, silver = p.silver, workers = p.workers;
    apply(s, requireAction(s, [](Action a) { return a.kind == Kind::Sell && a.die == -1 && a.good == 4; }));
    check(s.active == actor && s.effect == Effect::None && p.used[0] && !p.used[1], "Bonus chain used an extra natural die");
    check(p.score == score + 12 && p.silver == silver + 2 && p.workers == workers + 1,
          "Free sale did not trigger knowledge 3 and 4");
    p.knowledge[13] = p.knowledge[14] = true;
    apply(s, requireAction(s, [](Action a) { return a.kind == Kind::Workers; }));
    check(p.silver == silver + 3 && p.workers == workers + 5, "Recruit did not combine knowledge 13 and 14");

    State race = newGame(4, 17);
    int target = 0;
    while (board()[target].color != Color::Mine) ++target;
    const int areaSize = static_cast<int>(regions()[target].size());
    for (int claim = 0; claim < 3; ++claim) {
        const int id = race.order[claim];
        race.active = id;
        race.turnIndex = claim;
        Player& owner = race.players[id];
        for (int i = 0; i < 37; ++i)
            if (i != target && board()[i].color == Color::Mine) owner.estate[i] = Tile{Color::Mine};
        const int neighbour = neighbors()[target].front();
        if (!owner.estate[neighbour]) owner.estate[neighbour] = Tile{board()[neighbour].color, 1, 2};
        owner.storage = {{Color::Mine}};
        owner.dice[0] = board()[target].die;
        apply(race, requireAction(race, [=](Action a) { return a.kind == Kind::Place && a.cell == target && a.die == 0; }));
        const int award = claim == 0 ? 7 : (claim == 1 ? 4 : 0);
        check(owner.score == areaSize * (areaSize + 1) / 2 + 10 + award, "Wrong region or color-completion bonus");
    }
}

void tilePlanningFeatures() {
    State s=newGame(2,19);
    auto& p=s.players[s.active];
    for (auto& depot:s.depots) depot.clear();
    for (auto& cargo:s.depotGoods) cargo.fill(0);
    auto knowledge=[&](int id) {
        State active=s;
        active.players[s.active].knowledge[id]=true;
        PlanFeatures f{};
        f[PayoutsLeft]=6-active.phase;
        knowledgePlan(active,id,f);
        return f;
    };
    p.goods={3,2,0,0,0,0}; p.sold={1,0,0,0,0,0};
    s.phase=3;
    auto mine=std::find_if(board().begin(),board().end(),[](Cell c){return c.color==Color::Mine;});
    p.estate[std::distance(board().begin(),mine)]=Tile{Color::Mine};
    check(knowledge(2)[MineWorkerIncome]==3, "Existing mine must pay at all remaining phase ends");
    check(knowledge(3)[ExtraSilver]==2 && knowledge(4)[ExtraWorkers]==2,
          "Sale bonus depends on stacks, not unit count");
    check(knowledge(15)[BankedKnowledge]==3 && knowledge(15)[ReserveTargets]==1 &&
          knowledge(25)[BankedKnowledge]==1 && knowledge(25)[ReserveTargets]==5,
          "Sold types and sold units have different endgame targets");
    s.depotGoods[0][0]=2; s.depotGoods[1][1]=3;
    check(knowledge(5)[ExtraCargo]==2, "Adjacent-depot upgrade must compare single and combined legal loads");
    s.depots[0]={{Color::Building,Bank},{Color::Knowledge,2},{Color::Pasture,Sheep,3}};
    s.depots[6]={{Color::Mine}};
    auto rewards=[&](Effect e) { s.effect=e; PlanFeatures f{}; buildingPlan(s,f); return f; };
    auto church=rewards(Effect::Church), workshop=rewards(Effect::Workshop), market=rewards(Effect::Market);
    check(church[BonusChoices]==1 && church[RewardFaces+tileFace({Color::Knowledge,2})-1] &&
          !church[RewardFaces+tileFace({Color::Mine})-1], "Church included a black-market or ineligible reward");
    check(workshop[BonusChoices]==1 && workshop[RewardFaces+tileFace({Color::Building,Bank})-1] &&
          market[BonusChoices]==1 && market[RewardFaces+tileFace({Color::Pasture,Sheep,3})-1],
          "Market and workshop need distinct sets of eligible faces");
    State churchTest=s;
    auto& builder=churchTest.players[churchTest.active];
    builder.storage={{Color::Building,Church}};
    builder.workers=5;
    churchTest.effect=Effect::None;
    churchTest.depots[1]={{Color::Knowledge,4}};
    auto buildChurch=requireAction(churchTest,[](Action a){return a.kind==Kind::Place;});
    std::set<int> settled;
    publicBranches(churchTest,buildChurch,[&](const BranchKey& path,const State& after) {
        if (path[1]!=int(Kind::Take)) return;
        check(path[3]<6, "Church selected a hidden or black-market reward");
        if (path[7]!=2) return;
        settled.insert(path[2]);
        int expected=path[2]==tileFace({Color::Knowledge,2}) ? 3 : 0;
        check(branchState(after)[6]==expected,
              "Church projected mine payments leaked across different reward tiles");
    });
    check(settled.size()==2, "Church test did not exercise two distinct yellow rewards");
    auto warehouse=rewards(Effect::Warehouse);
    check(warehouse[BestBonusScore]==6 && warehouse[BonusChoices]==2, "Warehouse must score its real sale choices");
    p.dice={1,2}; p.used={false,true}; p.workers=0;
    s.depots[3]={{Color::Castle}};
    check(knowledge(12)[DiscountedRollTargets]>0, "Missing reduced depot adjustment costs across rolls");
    p.goods.fill(0);
    check(rewards(Effect::Warehouse)[BonusChoices]==0, "Empty warehouse must have no rewarding sale");
}

void pastureAndPhaseIncome() {
    State s = newGame(3, 215);
    Player& p = s.players[s.active];
    int target = 0;
    while (board()[target].color != Color::Pasture || regions()[target].size() < 4) ++target;
    const auto& group = regions()[target];
    int remote = -1, isolated = -1;
    for (int i = 0; i < 37; ++i) {
        if (board()[i].color != Color::Pasture || i == target) continue;
        if (std::find(group.begin(), group.end(), i) == group.end()) isolated = i;
        else if (std::find(neighbors()[target].begin(), neighbors()[target].end(), i) == neighbors()[target].end()) remote = i;
    }
    check(remote >= 0 && isolated >= 0, "Expected separated livestock spaces on board 1");
    p.estate[remote] = Tile{Color::Pasture, Sheep, 4};
    p.estate[isolated] = Tile{Color::Pasture, Sheep, 3};
    int edge = neighbors()[target].front();
    p.estate[edge] = Tile{board()[edge].color, board()[edge].color == Color::Pasture ? int(Pig) : 1, 2};
    p.storage = {{Color::Pasture, Sheep, 2}};
    p.knowledge[7] = true;
    p.dice[0] = board()[target].die;
    auto pasture = requireAction(s, [=](Action a) { return a.kind == Kind::Place && a.cell == target && a.die == 0; });
    auto forecast = actionFeatures(s, pasture, endPoints(p).knowledge);
    check(forecast.herdTiles == 2 && forecast.pasture == 8 && forecast.region == 0 && forecast.colorBonus == 0,
          "Pasture forecast mixed species, regions or completion bonuses");
    apply(s, pasture);
    check(p.score == (4 + 1) + (2 + 1), "Livestock must rescore only matching tiles in the same pasture");

    s.round = 5;
    s.turnIndex = 2;
    s.active = s.order.back();
    auto& last = s.players[s.active];
    last.used = {true, true};
    last.silver = 2;
    last.knowledge[2] = true;
    for (int i = 0; i < 37; ++i) if (board()[i].color == Color::Mine) last.estate[i] = Tile{Color::Mine};
    const int mines = std::count_if(board().begin(), board().end(), [](Cell c) { return c.color == Color::Mine; });
    const int workers = last.workers;
    apply(s, requireAction(s, [](Action a) { return a.kind == Kind::End; }));
    check(s.phase == 2 && s.round == 1 && last.silver == 2 + mines && last.workers == workers + mines,
          "Phases must pay for each mine, including knowledge 2");
    check(std::any_of(s.depots[5].begin(), s.depots[5].end(), [](Tile t) { return t.color == Color::Mine; }),
          "Three-player phase B must replace the depot six castle with a mine");
}

void liveKnowledgeValue() {
    State s = newGame(2, 11);
    auto& p = s.players[0];
    // Isolate knowledge from the building's own value and region bonuses.
    // The public score stays unchanged until settlement.
    auto checkValue = [&](int expected) {
        p.knowledge[22] = false;
        const double before = heuristicPlayerValue(s, 0);
        p.knowledge[22] = true;
        const double gain = heuristicPlayerValue(s, 0) - before;
        check(p.score == 0 && endPoints(p).knowledge == expected && std::abs(gain - expected) < 1e-8,
              "Search must credit installed scoring knowledge exactly once as the estate grows");
    };
    checkValue(0);
    int banks = 0;
    for (int i = 0; i < 37 && banks < 3; ++i) {
        if (board()[i].color != Color::Building) continue;
        const auto& region = regions()[i];
        if (i != region.front()) continue;
        p.estate[i] = Tile{Color::Building, Bank};
        checkValue(4 * ++banks);
    }
    check(banks >= 2, "Expected multiple independent city regions");
}

void finalAwardsAndTies() {
    Player p;
    p.goods = {0, 3, 2, 0, 0, 0};
    p.sold = {0, 0, 3, 0, 0, 2};
    p.workers = 5;
    p.silver = 4;
    p.bonuses = {1, 0, 2, 0, 0, 0};
    p.estate[0] = Tile{Color::Pasture, Sheep, 4};
    p.estate[1] = Tile{Color::Pasture, Cow, 3};
    p.estate[2] = Tile{Color::Pasture, Sheep, 2};
    p.estate[3] = Tile{Color::Building, Watchtower};
    for (int id : {15, 17, 24, 25, 26}) {
        p.knowledge[id] = true;
        p.estate[id] = Tile{Color::Knowledge, id};
    }
    const auto bonus = endPoints(p);
    check(bonus.goods == 5 && bonus.workers == 2 && bonus.silver == 4, "Final resources scored incorrectly");
    check(bonus.knowledge == 6 + 4 + 8 + 5 + 4, "Endgame knowledge scored incorrectly");

    State s = newGame(2, 10);
    const int first = s.order[0], last = s.order[1];
    check(ranking(s).front() == last, "Turn order tiebreak should reward the later player");
    s.players[last].estate[0] = Tile{Color::Ship};
    check(ranking(s).front() == first, "First tiebreak should reward the player with more empty estate hexes");
}

void searchLastDie(int players) {
    State s = newGame(players, 42);
    s.phase = 5;
    s.round = 5;
    s.turnIndex = players - 1;
    s.active = s.order.back();
    Player& p = s.players[s.active];
    p.used = {true, false};
    p.dice = {2, 4};
    p.goods = {0, 0, 0, 4, 0, 0};
    p.silver = 0;
    p.workers = 0;
    const auto moves = legalActions(s);
    const int lastLevel = players == 2 ? 4 : 2;
    for (int level = 1; level <= lastLevel; ++level) {
        const int index = choose_action(s, level, regressionBudget);
        check(index >= 0 && index < static_cast<int>(moves.size()), "Invalid endgame search choice");
        check(moves[index].kind == Kind::Sell && moves[index].good == 3, "Search missed a decisive last-die sale");
    }
    if (players == 2) {
        apply(s, requireAction(s, [](Action a) { return a.kind == Kind::Sell && a.good == 3; }));
        check(s.finished, "Expected a settled final position");
        for (int seat = 0; seat < players; ++seat) {
            const int actual = s.players[seat].score - s.players[1 - seat].score;
            check(std::abs(predictedFinalMargin(s, seat) - actual) < 0.05,
                  "Value model failed to use the actual final score margin");
        }
        for (int level : {3, 4})
            check(choose_action(s, level, regressionBudget) == -1, "Model selected an action after scoring");
    }
}

void valueModelSeatSymmetry() {
    State s = newGame(2, 53, {2, 6});
    apply(s, requireAction(s, [](Action a) { return a.kind == Kind::Take; }));
    State swapped = s;
    std::swap(swapped.players[0], swapped.players[1]);
    swapped.active = 1 - s.active;
    for (int& seat : swapped.order) seat = 1 - seat;
    for (int seat : {0, 1}) {
        check(valueFeatures(s, seat) == valueFeatures(swapped, 1 - seat), "Model features depended on the seat number");
        check(predictedFinalMargin(s, seat) == predictedFinalMargin(swapped, 1 - seat),
              "Renumbering the seats changed the estimated margin");
    }
    check(std::abs(predictedFinalMargin(s, 0) + predictedFinalMargin(s, 1)) < 0.001,
          "The two players' estimated score margins disagree");
    for (Color color : {Color::Building, Color::Knowledge}) {
        s.players[0].storage = {{color, color == Color::Building ? Bank : 8}};
        const auto before = valueFeatures(s, 0);
        s.players[0].storage.front().kind = color == Color::Building ? BoardingHouse : 2;
        check(before != valueFeatures(s, 0), "Model discarded the printed type of a reserve tile");
    }
}

void searchContestedShipping() {
    State s = newGame(2, 41);
    s.phase = s.round = 5;
    for (auto& depot : s.depots) depot.clear();
    for (auto& goods : s.depotGoods) goods.fill(0);
    s.depotGoods[0][0] = s.depotGoods[3][3] = 4;
    for (Player& p : s.players) {
        p.goods.fill(0);
        p.workers = p.silver = 0;
        p.storage = {{Color::Ship}};
    }
    Player& first = s.players[s.order.front()];
    first.used[0] = true;
    first.dice[1] = 2;
    first.score = 3;
    apply(s, requireAction(s, [](Action a) { return a.kind == Kind::Place && a.die == 1; }));

    // Either cargo gives the first player 7 final points. The opponent can
    // place a ship with the 2 and sell four matching goods for 8 plus a coin.
    // Taking that cargo wins; taking the other loses.
    for (int saleDie : {1, 4}) {
        s.players[s.order.back()].dice = {2, saleDie};
        const auto moves = legalActions(s);
        const Action pick = moves.at(choose_action(s, 2, regressionBudget));
        check(pick.kind == Kind::Collect && pick.mask == (1 << (saleDie - 1)),
              "Search left a winning shipment to the opponent despite their public dice");
    }
}

State duelRound(int seed, int round) {
    State s = newGame(2, seed);
    while ((s.phase - 1) * 5 + s.round < round) {
        const auto moves = legalActions(s);
        apply(s, moves.at(choose_action(s, 1)));
    }
    return s;
}

void duelSearchVersions() {
    using namespace std::chrono_literals;
    // A single expansion exposes the opening proposed by the full-turn beam.
    // The mine wins the one-action comparison. The castle can chain a second castle.
    const auto combo = duelRound(2, 11);
    const auto moves = legalActions(combo);
    auto buy = [&](DuelSearch version, Color color) {
        const Action& move = moves.at(choose_action(combo, 2, {30s, 1}, version));
        return move.kind == Kind::Buy && combo.depots[move.depot][move.tile].color == color;
    };
    check(buy(DuelSearch::V1, Color::Mine), "Baseline opening changed");
    for (auto version : {DuelSearch::V2, DuelSearch::V3, DuelSearch::V0_4, DuelSearch::V0_5}) {
        check(buy(version, Color::Castle), "Turn search missed the two-castle chain");
        for (int seed : {27, 58}) {
            State s = duelRound(seed, 25);
            const int first = s.active;
            // Both lines have been checked by exhaustive final-round minimax.
            // 27 denies cargo, 58 sells before buying and placing a tower.
            while (!s.finished) {
                const auto legal = legalActions(s);
                apply(s, legal.at(choose_action(s, 2, {5s, 1}, version)));
            }
            const int diff = s.players[first].score - s.players[1 - first].score;
            check(diff == (seed == 27 ? -5 : 28), "Final-round search lost guaranteed points");
        }
    }

    // The penultimate round must reach settlement regardless of who wins
    // initiative. No nonterminal estimate should affect this search.
    const auto late = duelRound(1, 24);
    const MctsBudget budget{30s, 1024};
    const int exact = choose_action(late, 2, budget, DuelSearch::V2);
    for (auto version : {DuelSearch::V3, DuelSearch::V0_4, DuelSearch::V0_5})
        check(choose_action(late, 2, budget, version) == exact,
              "Strategic estimate changed a search reaching the actual final score");

    RootTrialStats stats;
    const auto opening = newGame(2, 135);
    const int pick = choose_action(opening, 2, budget, DuelSearch::V0_5, &stats);
    check(pick >= 0 && pick < static_cast<int>(legalActions(opening).size()),
          "Paired root search returned an illegal move");
    check(stats.candidates > 1 && stats.candidates <= 12 && stats.trialVisits == stats.candidates * 8,
          "Early root trials were not balanced");
    check(stats.finalists == 4 && stats.pairedWorlds == 85 && stats.simulations == 683 + 4 * 85,
          "Paired search used a partial comparison or exceeded its cap");
    const int single = choose_action(opening, 2, {30s, 1}, DuelSearch::V0_5, &stats);
    check(stats.simulations == 1 && !stats.pairedWorlds && single == stats.shortChoice,
          "A single rollout must fall back to the first-pass choice");
    const auto lastFour = duelRound(1, 22);
    check(choose_action(lastFour, 2, budget, DuelSearch::V0_5, &stats) ==
          choose_action(lastFour, 2, budget, DuelSearch::V0_4) && stats.pairedWorlds == 0,
          "Settlement should use the existing endgame search");
}

void searchInformationBoundary(int players) {
    // The end of a phase forces hard search to sample new supplies and dice.
    State a = newGame(players, 37);
    a.round = 5;
    a.turnIndex = players - 1;
    a.active = a.order.back();
    a.players[a.active].used[0] = true;
    State b = a;
    std::mt19937 custom(90210);
    for (auto& bag : b.bags) std::shuffle(bag.begin(), bag.end(), custom);
    std::shuffle(b.goodsBag.begin(), b.goodsBag.end(), custom);
    b.rng.seed(6161);
    auto rngBefore = a.rng;
    for (unsigned sample : {0u, 1u}) {
        auto left = publicSearchWorld(a, sample), right = publicSearchWorld(b, sample);
        check(left.rng == right.rng && left.goodsBag == right.goodsBag,
              "External policy probe sampled the live dice or goods order");
        for (size_t i = 0; i < left.bags.size(); ++i) {
            check(std::equal(left.bags[i].begin(), left.bags[i].end(),
                             right.bags[i].begin(), right.bags[i].end(), [](Tile x, Tile y) {
                                 return x.color == y.color && x.kind == y.kind && x.count == y.count;
                             }), "External policy probe sampled the live tile order");
        }
    }
    check(publicSearchWorld(a, 0).rng != publicSearchWorld(a, 1).rng,
          "Distinct public samples reused the same future dice");
    if (players == 2) {
        for (int seat : {0, 1}) {
            check(valueFeatures(a, seat) == valueFeatures(b, seat), "Hidden information leaked into model inputs");
            check(predictedFinalMargin(a, seat) == predictedFinalMargin(b, seat), "Hidden information changed the prediction");
        }
    }
    const int lastLevel = players == 2 ? 4 : 2;
    for (int level = 0; level <= lastLevel; ++level) {
        int pick = choose_action(a, level, regressionBudget);
        check(pick >= 0 && pick < static_cast<int>(legalActions(a).size()), "Search returned an illegal index");
        check(pick == choose_action(b, level, regressionBudget), "Hidden supply order or live random generator leaked into search");
    }
    if (players == 2) {
        const MctsBudget budget{std::chrono::seconds(30), 1024};
        for (auto version : {DuelSearch::V1, DuelSearch::V2, DuelSearch::V3, DuelSearch::V0_4, DuelSearch::V0_5})
            check(choose_action(a, 2, budget, version) == choose_action(b, 2, budget, version),
                  "Duel search used the hidden bag order at a phase change");
    }
    check(a.rng == rngBefore, "Analysis changed the live dice stream");
}

// Compare the reused candidate state with a fresh copy and the full rules,
// including round changes, mine income, final scoring and stable ties.
void checkCandidateOrder(const State& s, const std::vector<Action>& moves) {
    std::vector<double> scores;
    for (const auto& move : moves) {
        State next = s;
        apply(next, move);
        scores.push_back(heuristicPlayerValue(next, s.active));
    }
    std::vector<int> expected(moves.size());
    std::iota(expected.begin(), expected.end(), 0);
    std::stable_sort(expected.begin(), expected.end(), [&](int a, int b) { return scores[a] > scores[b]; });
    check(heuristicActionOrder(s, moves) == expected, "Candidate order disagrees with full rule transitions");
    check(heuristicFirstAction(s, moves) == expected.front(), "Rollout and expansion chose different first moves");
}

void hardSearchTimeBudget() {
    using Clock = std::chrono::steady_clock;
    using namespace std::chrono_literals;

    State s = newGame(2, 135);
    const auto moves = legalActions(s);
    check(moves.size() > 1, "Expected a branching opening");
    for (auto version : {DuelSearch::V3, DuelSearch::V0_4, DuelSearch::V0_5}) {
        const auto start = Clock::now();
        const int choice = choose_action(s, 2, {}, version);
        const auto elapsed = Clock::now() - start;
        check(choice >= 0 && choice < static_cast<int>(moves.size()), "Timed search returned an illegal action");
        check(elapsed >= 850ms && elapsed < 1500ms, "Hard opening search did not use its one-second budget");
    }

    const auto fastStart = Clock::now();
    const int fallback = choose_action(s, 2, MctsBudget{0ms});
    check(fallback >= 0 && fallback < static_cast<int>(moves.size()), "Expired budget returned an illegal action");
    const int preferred = static_cast<int>(moves.size()) - 1;
    check(guidedRootSearch(s, MctsBudget{0ms}, fastStart, {preferred, 0}) == preferred,
          "Expired guided search discarded the model's first candidate");

    // A city hall with an empty reserve can only skip the extra placement.
    s.effect = Effect::CityHall;
    check(legalActions(s).size() == 1, "Expected a forced bonus action");
    check(choose_action(s, 2) == 0, "Hard search missed the forced action");
    s.finished = true;
    check(choose_action(s, 2) == -1, "Hard search accepted a move after the game");
    check(Clock::now() - fastStart < 500ms, "Expired, forced or terminal search consumed the thinking budget");
}

void nominatedRootTrials() {
    using namespace std::chrono_literals;
    using Clock = std::chrono::steady_clock;
    State state = newGame(2, 4781);
    state.players[state.active].dice = {1, 2};
    const auto moves = legalActions(state);
    check(moves.size() >= 8, "Expected eight legal opening candidates");
    const std::vector<int> nominees{7, 4, 1};
    for (int simulations : {2, 12, 24}) {
        RootTrialStats stats;
        const auto budget = MctsBudget{30s, simulations};
        int pick = guidedRootSearch(state, budget, Clock::now(), nominees, 4, &stats);
        check(stats.candidates == 3 && stats.trialVisits == std::min(simulations, 12)
              && stats.simulations == simulations, "Root warmup exceeded or lost simulations");
        if (simulations == 2)
            check(pick == 7 || pick == 4, "Root warmup skipped the nomination order");
        State reordered = state;
        for (auto& bag : reordered.bags) std::reverse(bag.begin(), bag.end());
        std::reverse(reordered.goodsBag.begin(), reordered.goodsBag.end());
        reordered.rng.seed(7901);
        check(guidedRootSearch(reordered, budget, Clock::now(), nominees, 4) == pick,
              "Root nomination exposed hidden tile order or dice");
    }
}

void rootPuctPriors() {
    using namespace std::chrono_literals;
    using Clock = std::chrono::steady_clock;
    State state = newGame(2, 4781);
    state.players[state.active].dice = {1, 2};
    const auto moves = legalActions(state);
    check(moves.size() > 2, "Expected at least three root moves");
    std::vector<double> priors(moves.size(), .001 / (moves.size() - 2));
    std::vector<int> visits;
    for (double first : {.55, .8}) {
        priors[0] = first;
        priors[1] = .999 - first;
        rootPuctSearch(state, {30s, 2}, Clock::now(), priors, 5, visits);
        check(visits[0] == (first > .7 ? 2 : 1) && visits[0] + visits[1] == 2,
              "PUCT used ranks instead of prior weights on the second root selection");
    }
    State hidden = state;
    for (auto& bag : hidden.bags) std::reverse(bag.begin(), bag.end());
    std::reverse(hidden.goodsBag.begin(), hidden.goodsBag.end());
    hidden.rng.seed(8891);
    std::vector<int> other;
    rootPuctSearch(state, {30s, 96}, Clock::now(), priors, 5, visits);
    rootPuctSearch(hidden, {30s, 96}, Clock::now(), priors, 5, other);
    check(visits == other && std::accumulate(visits.begin(), visits.end(), 0) == 96,
          "PUCT did not preserve the simulation budget or hidden-information boundary");
}

void advancedEstates() {
    for (int map = 2; map <= 9; ++map) {
        const auto& cells = board(map);
        std::vector<int> castles;
        for (int i = 0; i < 37; ++i) if (cells[i].color == Color::Castle) castles.push_back(i);
        check(cells.size() == 37 && castles.size() == 4, "Advanced estate has an invalid terrain layout");
        for (int i = 0; i < 37; ++i) {
            const auto& component = regions(map)[i];
            check(std::find(component.begin(), component.end(), i) != component.end(), "Region omitted its own cell");
            for (int member : component) check(cells[member].color == cells[i].color, "Region crosses a terrain boundary");
            for (int neighbor : neighbors()[i]) if (cells[i].color == cells[neighbor].color)
                check(std::find(component.begin(), component.end(), neighbor) != component.end(), "Same-color region was split");
        }
        State s = newGame(2, 1234, {map, map}, {castles.front(), castles.back()});
        for (int seat = 0; seat < 2; ++seat) {
            const int start = seat == 0 ? castles.front() : castles.back();
            check(s.players[seat].map == map && s.players[seat].estate[start] &&
                  s.players[seat].estate[start]->color == Color::Castle, "Chosen advanced starting castle was not honored");
        }

        // Complete a mine region on this particular map. Some estates join all
        // three mines; only those should award the first color bonus here.
        Player& p = s.players[s.active];
        int target = 0;
        while (cells[target].color != Color::Mine) ++target;
        const auto& mines = regions(map)[target];
        for (int member : mines) if (member != target) p.estate[member] = Tile{Color::Mine};
        if (mines.size() == 1) {
            const int neighbor = neighbors()[target].front();
            p.estate[neighbor] = Tile{cells[neighbor].color, 1, 2};
        }
        p.storage = {{Color::Mine}};
        p.dice[0] = cells[target].die;
        apply(s, requireAction(s, [=](Action a) {
            return a.kind == Kind::Place && a.die == 0 && a.cell == target && a.workers == 0;
        }));
        const int size = static_cast<int>(mines.size());
        const int totalMines = std::count_if(cells.begin(), cells.end(), [](const Cell& c) { return c.color == Color::Mine; });
        check(p.score == size * (size + 1) / 2 + 10 + (size == totalMines ? 5 : 0),
              "Advanced mine region or color completion was scored using a different estate");
    }
}

void competingStorageSites() {
    // In this opening one estate acquires three buildings that all want the
    // same singleton city. Valuing that completion three times caused the AI
    // to stop building and recruit for the rest of the game.
    State s = newGame(2, 123);
    for (int steps = 0; !s.finished; ++steps) {
        check(steps < 400, "Storage-site regression game failed to terminate");
        const auto moves = legalActions(s);
        apply(s, moves.at(choose_action(s, 1)));
    }
    for (const Player& p : s.players) {
        const auto occupied = std::count_if(p.estate.begin(), p.estate.end(), [](const auto& t) { return t.has_value(); });
        check(occupied >= 8, "AI stopped developing after acquiring competing reserve tiles");
    }
}

struct Timing {
    int count = 0;
    double totalMs = 0, maxMs = 0;
};

void fullMatch(int count, int seed, bool useAI, std::array<Timing, 3>& timings,
               const std::vector<int>& maps = {}) {
    State s = newGame(count, seed, maps);
    std::mt19937 rng(seed + 13);
    std::array<int, 4> naturalActions{};
    int decisions = 0;
    while (!s.finished) {
        check(++decisions <= 600, "A complete game did not terminate");
        check(s.phase >= 1 && s.phase <= 5 && s.round >= 1 && s.round <= 5, "Calendar out of bounds");
        check(s.active == s.order[s.turnIndex], "Active player disagrees with current order");
        const auto moves = legalActions(s);
        check(!moves.empty(), "A nonterminal position has no moves");
        if (count == 2) checkCandidateOrder(s, moves);
        const int level = s.active % 3;
        int choice = 0;
        if (useAI) {
            const auto start = std::chrono::steady_clock::now();
            choice = choose_action(s, level, regressionBudget);
            const double elapsed = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            auto& t = timings[level];
            ++t.count;
            t.totalMs += elapsed;
            t.maxMs = std::max(t.maxMs, elapsed);
        } else {
            choice = static_cast<int>(rng() % moves.size());
        }
        check(choice >= 0 && choice < static_cast<int>(moves.size()), "Invalid action selected");
        const auto move = moves[choice];
        if (move.die >= 0) ++naturalActions[s.active];
        apply(s, move);
        int goodsTotal = static_cast<int>(s.goodsBag.size()) + (s.finished ? 0 : 5 - s.round);
        for (const auto& depot : s.depotGoods) goodsTotal += std::accumulate(depot.begin(), depot.end(), 0);
        for (const Player& p : s.players) {
            check(p.workers >= 0 && p.silver >= 0 && p.storage.size() <= 3, "Resource invariant failed");
            check(std::count_if(p.goods.begin(), p.goods.end(), [](int n) { return n > 0; }) <= 3, "Too many goods types");
            goodsTotal = std::accumulate(p.goods.begin(), p.goods.end(), goodsTotal);
            goodsTotal = std::accumulate(p.sold.begin(), p.sold.end(), goodsTotal);
            for (int i = 0; i < 37; ++i) if (p.estate[i])
                check(p.estate[i]->color == board(p.map)[i].color, "Tile on incorrect terrain");
        }
        check(goodsTotal == 42, "Goods lost between hidden stock, depots, players and sales");
    }
    for (int i = 0; i < count; ++i) {
        check(naturalActions[i] == 50, "Wrong natural action count across 25 rounds");
        check(s.players[i].finalPoints.total() == endPoints(s.players[i]).total(), "Wrong final settlement");
    }
    check(legalActions(s).empty() && choose_action(s) == -1, "Game accepted moves after scoring");
    const auto ranks = ranking(s);
    check(static_cast<int>(ranks.size()) == count, "Incomplete final ranking");
    for (int i = 1; i < count; ++i)
        check(s.players[ranks[i - 1]].score >= s.players[ranks[i]].score, "Ranking disagrees with score");
}

void mobilityCoverage() {
    State s = newGame(2, 123);
    for (auto& depot : s.depots) depot.clear();
    auto& p = s.players[s.active];
    p.storage.clear();
    p.goods.fill(0);
    p.workers = 0;
    p.goods[0] = 2;
    p.goods[3] = 1;
    const auto m = mobilityFeatures(s);
    check(m[4] == 1 && m[9] == 4 && m[3*pipWidth+9] == 2, "Sale rewards by pip");
    check(m[6*pipWidth+3] == 2 && m[6*pipWidth+5] == 2, "Both orders of a two-sale roll");
    p.dice = {6, 6};
    check(mobilityFeatures(s) == m, "Fresh dice coverage depended on current dice");
    p.goods[3] = 0;
    check(mobilityFeatures(s)[6*pipWidth+5] == 0, "Sold one stack twice");
    p.workers = 1;
    check(mobilityFeatures(s)[6*pipWidth+4] == 3, "Circular worker adjustment");
}

} // namespace

int main() {
    try {
        std::array<Timing, 3> timings{};
        for (int count = 2; count <= 4; ++count) checkInitialState(count);
        diceAndStorage();
        placeAndCollect();
        chainsAndRegions();
        tilePlanningFeatures();
        mobilityCoverage();
        pastureAndPhaseIncome();
        liveKnowledgeValue();
        finalAwardsAndTies();
        for (int players : {2, 4}) searchLastDie(players);
        valueModelSeatSymmetry();
        searchContestedShipping();
        duelSearchVersions();
        for (int players : {2, 3}) searchInformationBoundary(players);
        hardSearchTimeBudget();
        nominatedRootTrials();
        rootPuctPriors();
        competingStorageSites();
        advancedEstates();
        for (int count = 2; count <= 4; ++count) {
            for (int seed = 1; seed <= 5; ++seed) fullMatch(count, seed, false, timings);
            fullMatch(count, 711 + count, true, timings);
        }
        fullMatch(4, 201, true, timings, {2, 3, 4, 5});
        fullMatch(4, 202, true, timings, {6, 7, 8, 9});
        std::cout << "Passed rule and information-boundary checks and 21 complete games.\n";
        for (int level = 0; level < 3; ++level) {
            const auto& t = timings[level];
            std::cout << "AI " << level << (level == 2 ? " (96 simulations)" : "") << ": " << t.count << " decisions, "
                      << t.totalMs / t.count << " ms mean, " << t.maxMs << " ms max\n";
        }
    } catch (const std::exception& error) {
        std::cerr << "Test failed: " << error.what() << '\n';
        return 1;
    }
}
