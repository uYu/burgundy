#include "game.hpp"
#include "search.hpp"
#include "duel_tree.hpp"
#include "value_model.hpp"
#include "../scripts/graph-effects.hpp"
#include "../scripts/graph-branches.hpp"
#include "../scripts/graph-mobility.hpp"
#include "../cpp/ability_features.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <initializer_list>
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

void knowledge6Purchases() {
    State s = newGame(2, 317);
    const int seat = s.active;
    auto& p = s.players[seat];
    s.depots = {};
    const Tile tower{Color::Building, Watchtower};
    s.depots[0] = {{Color::Castle}, tower, {Color::Ship}, {Color::Mine},
                   {Color::Knowledge, 12}, {Color::Pasture, Sheep, 2}};
    s.depots[5] = {{Color::Building, Bank}};
    s.depots[6] = {tower, {Color::Mine}};
    p.storage = {{Color::Knowledge, 6}};
    p.silver = p.workers = 4;
    const auto workerBuy = [](Action a) { return a.kind == Kind::Buy && a.depot < 6; };
    const auto blackBuy = [](Action a) { return a.kind == Kind::Buy && a.depot == 6; };
    check(!hasAction(s, workerBuy), "Knowledge 6 in storage must not enable purchases");
    p.storage.clear();
    p.knowledge[6] = p.knowledge[8] = p.knowledge[12] = true;
    p.workers = 1;
    check(!hasAction(s, workerBuy) && hasAction(s, blackBuy), "Silver or die discounts funded a worker purchase");
    p.workers = 4;
    int numbered = 0, black = 0;
    for (auto a : legalActions(s)) {
        if (workerBuy(a)) {
            ++numbered;
            check(a.die == -1 && a.workers == 2 && s.depots[a.depot][a.tile].color == Color::Building,
                  "Knowledge 6 must cost two workers and target only beige buildings");
        }
        if (blackBuy(a)) {
            ++black;
            check(a.die == -1 && !a.workers, "Black depot must only accept silver");
        }
    }
    check(numbered == 2 && black == 2, "Incorrect building or black market choices");
    PlanFeatures plan{};
    knowledgePlan(s, 6, plan);
    check(plan[ExtraBuyFaces] == 2 && plan[MarketTargets] == 2, "Plan included non-building or black tiles");
    for (bool workersFirst : {true, false}) {
        State turn = s;
        ActionReport payment;
        if (!workersFirst) apply(turn, requireAction(turn, blackBuy));
        apply(turn, requireAction(turn, workerBuy), &payment);
        check(turn.usedKnowledge6 && !hasAction(turn, workerBuy) && hasAction(turn, blackBuy) == workersFirst &&
              payment.workers == -2 && !payment.silver, "Worker purchase shared a limit or charged twice");
        if (workersFirst) apply(turn, requireAction(turn, blackBuy));
        auto& actor = turn.players[seat];
        check(turn.bought && !hasAction(turn, blackBuy) && !hasAction(turn, workerBuy) &&
              actor.silver == 2 && actor.workers == 2 && actor.used == p.used && actor.storage.size() == 2,
              "Purchases must preserve dice and each be limited to one per turn");
        actor.used.fill(true);
        apply(turn, requireAction(turn, [](Action a){ return a.kind == Kind::End; }));
        check(turn.active != seat && !turn.bought && !turn.usedKnowledge6, "Purchase limits leaked into the next turn");
    }

    p.used[0] = true;
    p.silver = p.workers = 0;
    const auto recruit = requireAction(s, [](Action a){ return a.kind == Kind::Workers; });
    State empty = s;
    empty.depots[0] = {{Color::Castle}};
    empty.depots[5].clear();
    apply(empty, recruit);
    check(empty.active != seat, "No numbered buildings left but the turn stayed open");
    apply(s, recruit);
    check(s.active == seat && hasAction(s, workerBuy) && !hasAction(s, blackBuy),
          "Recruiting with the last die must unlock a worker purchase without silver");
    apply(s, requireAction(s, workerBuy));
    check(s.active != seat && !p.workers && p.storage.front().kind == Watchtower && !p.score,
          "A purchased building belongs in storage and must not trigger its effect");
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

State duelRound(int seed, int round, bool classicPrefix = false) {
    State s = newGame(2, seed);
    s.replayClassic6 = classicPrefix;
    while ((s.phase - 1) * 5 + s.round < round) {
        const auto moves = legalActions(s);
        apply(s, moves.at(choose_action(s, 1)));
    }
    s.replayClassic6 = false;
    return s;
}

void duelEndgame() {
    using namespace std::chrono_literals;
    // The winning take is outside the intermediate policy's usual top five.
    State last = duelRound(29, 25);
    while (last.turnIndex == 0)
        apply(last, legalActions(last).at(choose_action(last, 1)));
    const int seat = last.active;
    // Moving the opponent's total up or down must not make a guaranteed
    // loss or win an excuse to give up points.
    for (int level : {1, 2}) for (int shift : {0, 30, -30}) {
        State s = last;
        s.players[1 - seat].score += shift;
        const auto pick = legalActions(s).at(choose_action(s, level));
        check(pick.kind == Kind::Take, "Missed the decisive final take");
        const auto& tile = s.depots.at(pick.depot).at(pick.tile);
        check(tile.color == Color::Knowledge && tile.kind == 10,
              "Missed the final knowledge tile");
        apply(s, pick);
        while (!s.finished)
            apply(s, legalActions(s).at(choose_action(s, level)));
        check(s.players[seat].score == 169 && s.players[1 - seat].score == 164 + shift,
              "Final-turn search gave away points when the winner was already decided");
    }

    MctsBudget extra{30s, 512};
    extra.checkLastTurn = true;
    for (int round : {21, 22, 23, 24, 25}) {
        State s = duelRound(11, round);
        RootTrialStats base, trial, replay;
        const int old = choose_action(s, 2, {30s, 512}, DuelSearch::CatBoost, &base);
        const int next = choose_action(s, 2, extra, DuelSearch::CatBoost, &trial);
        check(!base.lastTurnChecks && !base.lastTurnImprovements,
              "Default search ran experimental endgame checks");
        if (round == 22 || round == 23) {
            check(trial.simulations == 512 && trial.lastTurnImprovements > 0 &&
                  trial.lastTurnImprovements <= trial.lastTurnChecks && trial.lastTurnChecks <= 512,
                  "Final-turn checks were skipped or counted more than once per simulation");
            auto hidden = publicSearchWorld(s, 17);
            check(choose_action(hidden, 2, extra, DuelSearch::CatBoost, &replay) == next &&
                  trial.treeActions == replay.treeActions && trial.lastTurnChecks == replay.lastTurnChecks &&
                  trial.lastTurnImprovements == replay.lastTurnImprovements,
                  "Final-turn checks read hidden draws");
        } else {
            check(!trial.lastTurnChecks && !trial.lastTurnImprovements && old == next &&
                  trial.treeActions == base.treeActions,
                  "Final-turn rollout changed another search horizon or the exact solver");
        }
    }
}

void phaseFiveSearch() {
    using namespace std::chrono_literals;
    MctsBudget baseline{30s, 1280}, five = baseline, wins = baseline;
    five.finale = DuelFinale::Margin;
    wins.finale = DuelFinale::WinReview;
    for (int round : {16, 20, 21, 22, 25}) {
        const State s = duelRound(11, round);
        RootTrialStats old, extended, review;
        const int original = choose_action(s, 2, baseline, defaultDuelSearch, &old);
        const int margin = choose_action(s, 2, five, defaultDuelSearch, &extended);
        const int pick = choose_action(s, 2, wins, defaultDuelSearch, &review);
        if (round == 21) {
            check(!old.simulatedPhaseEnds && extended.simulatedPhaseEnds == baseline.maxSimulations,
                  "Fifth phase did not add exactly the missing round");
        } else {
            check(original == margin && old.treeActions == extended.treeActions,
                  "Five-round margin experiment changed another round");
        }
        if (round < 21 || round == 25) {
            check(pick == original && !review.pairedWorlds && review.treeActions == old.treeActions,
                  "Win review changed the opening or final solver");
            continue;
        }
        RootTrialStats other;
        const int replay = choose_action(publicSearchWorld(s, 317), 2, wins, defaultDuelSearch, &other);
        check(pick == replay && review.winsGained == other.winsGained && review.winsLost == other.winsLost &&
              review.pairedWorlds == other.pairedWorlds && review.simulations <= baseline.maxSimulations &&
              review.simulatedPhaseEnds == review.simulations, "Win review budget or hidden information leak");
        for (int offset : {-500, 500}) {
            State decided = s;
            decided.players[s.active].score += offset;
            const int action = choose_action(decided, 2, wins, defaultDuelSearch, &review);
            check(action == review.shortChoice && !review.winsGained && !review.winsLost,
                  "Review overrode the margin pick with no difference in wins");
        }
    }
}

void advancedPenultimateSale() {
    using namespace std::chrono_literals;
    // Map 9, game 4 of the planning duel. Replay through the second player's
    // shipment in round 24, before the last die or any round 25 roll.
    State s = newGame(2, 210002, {9, 9}, {34, 20});
    constexpr int history[] = {
        11, 4, 6, 4, 1, 3, 1, 4, 6, 2, 6, 1, 1, 3, 1, 3, 3, 1, 0, 0, 0, 0, 7, 1,
        0, 1, 1, 2, 3, 4, 2, 1, 2, 11, 3, 0, 5, 0, 0, 0, 0, 3, 3, 2, 11, 12, 3, 4,
        0, 1, 46, 9, 0, 7, 1, 0, 0, 1, 25, 13, 2, 0, 9, 2, 1, 2, 9, 32, 3, 14, 0, 4,
        5, 4, 0, 30, 2, 4, 0, 1, 46, 3, 0, 5, 44, 4, 10, 0, 2, 43, 44, 5, 8, 2, 2, 81,
        3, 4, 5, 3, 1, 74, 7, 33, 0, 0, 16, 6, 53, 9, 6, 0, 5, 4, 3, 3, 6, 4, 1, 10,
        2, 2, 6, 13, 15, 57, 13, 0, 1, 14, 6, 3, 1, 9, 1, 0, 1, 7, 5, 1, 1, 11, 1,
    };
    for (int index : history) apply(s, legalActions(s).at(index));
    const auto& p = s.players[s.active];
    check(s.phase == 5 && s.round == 4 && s.turnIndex == 1 && s.active == 0 &&
          p.goods[1] == 2 && p.goods[2] == 1 && p.dice[1] == 3 && !p.used[1],
          "Round 24 sale replay reached the wrong position");

    // Across all 7,776 final rolls, selling the single 3 and ending wins
    // 4,866 times. Spending a worker to sell both 2s wins 4,248 times.
    constexpr MctsBudget budget{30s, 131072};
    RootTrialStats stats;
    const auto sale = legalActions(s).at(choose_action(s, 2, budget, defaultDuelSearch, &stats));
    check(sale.kind == Kind::Sell && sale.good == 2 && sale.workers == 0,
          "Advanced search missed the more profitable round 24 sale");
    check(stats.pairedWorlds >= 64 && stats.pairedWorlds <= 256 && stats.simulations == budget.maxSimulations,
          "Round 24 review skipped paired rolls or exceeded its budget");
    check(stats.challenger >= 0 && stats.shortChoice != stats.challenger &&
          (stats.winsGained > 0 || stats.winsLost > 0) && !(stats.winsGained && stats.winsLost),
          "Paired sale results disagree with the one-sided final roll advantage");
    RootTrialStats replay;
    const int again = choose_action(publicSearchWorld(s, 123), 2, {30s, 8192}, defaultDuelSearch, &replay);
    check(legalActions(s).at(again).good == sale.good && replay.pairedWorlds == stats.pairedWorlds &&
          replay.winsGained + replay.winsLost == stats.winsGained + stats.winsLost,
          "Sale review draws depended on the tree budget or hidden dice");
    choose_action(s, 2, {30s, 639}, defaultDuelSearch, &stats);
    check(!stats.pairedWorlds && stats.simulations == 639, "Insufficient budget for a win review");

    for (int leader : {0, 1}) {
        State decided = s;
        decided.players[leader].score += 500;
        const int pick = choose_action(decided, 2, {30s, 8192}, defaultDuelSearch, &stats);
        check(pick == stats.shortChoice && !stats.pairedWorlds && stats.simulations == 8192,
              "Round 24 review changed the margin choice in a decided game");
    }
    apply(s, sale);
    check(legalActions(s).at(choose_action(s, 2, {30s, 8192})).kind == Kind::End,
          "Advanced search spent silver after the winning sale");
}

void reserveLookahead() {
    // On the central board a building on cell 11 opens the castle at 6.
    // Compare just the reserve and recruiting decisions from this position.
    State s = newGame(2, 135);
    for (auto& depot : s.depots) depot.clear();
    s.depots[1] = {{Color::Castle}};
    auto& p = s.players[s.active];
    p.dice = {2, 3};
    p.workers = 3;
    p.silver = 0;
    const std::vector<Action> moves{
        requireAction(s, [](Action a){ return a.kind == Kind::Take && a.die == 0; }),
        requireAction(s, [](Action a){ return a.kind == Kind::Workers && a.die == 0; }),
    };
    auto reserve = [&](DuelSearch v) { return heuristicFirstAction(s, moves, v) == 0; };
    check(!reserve(DuelSearch::V0_6), "Credited a connection without a visible connector");
    s.depots[0] = {{Color::Building, Bank}};
    check(reserve(DuelSearch::V0_6) && !reserve(DuelSearch::V0_4),
          "Only the reserve rollout should value a future castle site");
    p.storage.swap(s.depots[0]);
    check(reserve(DuelSearch::V0_6), "Missed a connector already in reserve");
    s.phase = s.round = 5;
    check(!reserve(DuelSearch::V0_6), "Counted two future placements with one die left");
}

void abilityFeatures() {
    namespace a = burgundy::abilities;
    State s = newGame(2, 73);
    s.depots = {};
    auto& p = s.players[0];
    auto scoring = [&](int k) {
        p.knowledge = {};
        p.knowledge[k] = true;
        const Tile match{Color::Building, scoringBuilding(k)};
        p.storage = {match};
        s.depots[0] = {match};
        return a::extract(s, 0);
    };
    const auto warehouse = scoring(16), tower = scoring(17);
    check(warehouse[a::ReservePoints] == 4 && warehouse[a::MarketPoints] == 4 &&
          std::equal(warehouse.begin(), warehouse.begin() + a::OngoingCount, tower.begin()),
          "Matching knowledge must share scoring channels across buildings");
    s.depots = {};
    p.knowledge = {};
    p.storage = {{Color::Building, Bank}, {Color::Building, CityHall}};
    s.depots[6] = {{Color::Building, Bank}};
    auto features = a::extract(s, 0);
    check(features[a::OngoingCount + a::ImmediateSilver] == 2 &&
          features[a::OngoingCount + a::PurchaseUnlocked] == 1 &&
          features[a::OngoingCount + a::Count + a::PurchaseUnlocked] == 0 &&
          features[a::OngoingCount + a::PlaceOptions] == 1,
          "Bank must not finance its own purchase or city hall place itself");
    check(features == a::extract(publicSearchWorld(s, 111), 0),
          "Ability features depend on the hidden draw order");
    std::reverse(p.storage.begin(), p.storage.end());
    check(features == a::extract(s, 0), "Ability features depend on reserve slot order");
}

void duelTreeValue() {
    static_assert(defaultDuelSearch == DuelSearch::CatBoost && duel_weights::inputSize == 143);
    // Round 6 of the map 5 replay in test_duel_tree.py. The reference
    // correction comes from the 143-column region model in both orientations.
    State s = newGame(2, 330009, {5, 5}, {-2, -2});
    for (int index : {3, 3, 17, 4, 4, 7, 1, 1, 4, 3, 5, 7, 0, 3, 15, 9, 2, 2, 3, 0, 10, 2, 3, 1})
        apply(s, legalActions(s).at(index));
    const auto correction = [](const State& state) {
        return duelTreeCorrection(state, planningMargin(state));
    };
    check(s.phase == 2 && s.round == 1 && std::abs(planningMargin(s) - 15.93780494) < 1e-8,
          "Tree replay is not at the reference round");
    const double delta = correction(s);
    check(std::abs(delta - 1.7439089162732055) < 1e-8, "Native tree differs from region CatBoost prediction");
    // Independent Python estimates for a base board, an expansion board,
    // and a mixed opening with both tile modules enabled.
    check(std::abs(catBoostMargin(newGame(2, 73000001, {8,8}, {7,31})) + 1.3073724269934446) < 1e-8 &&
          std::abs(catBoostMargin(newGame(2, 73000002, {17,17}, {6,24})) + 2.4301529317351003) < 1e-8 &&
          std::abs(catBoostMargin(newGame(2, 73000055, {12,3}, {14,28}, NewTiles | WhiteCastles))
                   + 10.114729839282386) < 1e-8, "Unexpected live duel evaluator");
    check(correction(publicSearchWorld(s, 13)) == delta, "Tree value depends on hidden draw order");
    std::swap(s.players[0], s.players[1]);
    s.active = 1 - s.active;
    for (int& id : s.order) id = 1 - id;
    check(std::abs(correction(s) + delta) < 1e-8, "Tree correction depends on seat numbering");
}

void advancedInventory() {
    for (int expansions : {0, int(AllExpansions)}) {
        State s = newGame(2, 212, {1, 1}, {}, expansions);
        const Tile mine{Color::Mine}, ship{Color::Ship}, herd{Color::Pasture, Cow, 4};
        auto& left = s.players[0];
        auto& right = s.players[1];
        for (int i = 0; i < 37; ++i) {
            if (board()[i].color == Color::Mine) left.estate[i] = mine;
            if (board()[i].color == Color::Ship) right.estate[i] = ship;
        }
        // No adjacent pasture yet. This reserve still has future uses.
        for (int i = 0; i < 37; ++i)
            check(!canPlaceTile(left, herd, i), "Expected a disconnected pasture");
        left.storage = {herd};
        right.storage = {mine};
        if (expansions) right.storage.push_back({Color::Inn});
        const double base = planningMargin(s);
        const double expected = base + duelTreeCorrection(s, base);
        check(catBoostMargin(s) == expected, "A disconnected tile or inn lost its reserve value");
        left.storage = {mine, herd, mine};
        right.storage.insert(right.storage.begin(), ship);
        check(catBoostMargin(s) == expected && planningMargin(s) != base,
              "Full terrain counted as useful storage or affected the training baseline");
        check(left.storage.size() == 3 && left.storage[1].kind == Cow && right.storage[0].color == Color::Ship,
              "Projection changed real reserve slots");
    }
}

void advancedMoveEquivalence() {
    State s = newGame(2, 202, {1, 1});
    auto& p = s.players[s.active];
    p.goods.fill(0);
    p.workers = 4;
    p.silver = 2;
    const Tile cow{Color::Pasture, Cow, 2}, ship{Color::Ship};
    p.storage = {ship, ship, cow};
    s.depots = {};
    s.depots[0] = {cow, cow, {Color::Pasture, Cow, 3}, {Color::Pasture, Sheep, 2}};
    s.depots[1] = {cow};
    s.depots[6] = {{Color::Mine}, {Color::Mine}};
    for (int die : {1, 2}) {
        p.dice = {1, die};
        const auto legal = legalActions(s);
        RootTrialStats stats;
        const int index = choose_action(s, 2, {std::chrono::seconds(30), 512}, defaultDuelSearch, &stats);
        // Per distinct die: four depot offers x two discards, two ship
        // sites and recruiting. Buying a mine has two discards in total.
        check(legal.size() == 46, "Changed the public list of duplicate tiles");
        check(stats.rootMoves == 11 * die + 2 && stats.rootVisited == stats.rootMoves,
              "Duplicate moves changed the dice, depot, animal, quantity or placement choices");
        const auto& move = legal.at(index);
        check(move.discard != 1 && move.tile != 1 && (die != 1 || move.die != 1),
              "Advanced search returned a duplicate rather than the first legal move");
    }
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
    for (auto version : {DuelSearch::V2, DuelSearch::V3, DuelSearch::V0_4, DuelSearch::V0_5, DuelSearch::V0_6,
                         DuelSearch::V0_7, DuelSearch::V0_8, DuelSearch::V0_9, DuelSearch::CatBoost}) {
        check(buy(version, Color::Castle), "Turn search missed the two-castle chain");
        for (int seed : {27, 58}) {
            // Keep the original seed 58 puzzle up to the last round. With
            // knowledge 6 the tower now costs two workers, saving one point.
            State s = duelRound(seed, 25, seed == 58);
            const int first = s.active;
            bool boughtTower = false;
            while (!s.finished) {
                const auto legal = legalActions(s);
                const auto& pick = legal.at(choose_action(s, 2, {5s, 1}, version));
                if (s.active == first && pick.kind == Kind::Buy && pick.workers == 2)
                    boughtTower = s.depots[pick.depot][pick.tile].kind == Watchtower;
                apply(s, pick);
            }
            const int diff = s.players[first].score - s.players[1 - first].score;
            check(diff == (seed == 27 ? -5 : 29), "Final-round search lost guaranteed points");
            if (seed == 58) check(boughtTower, "Final-round search missed a knowledge 6 purchase");
        }
    }

    // The penultimate round must reach settlement regardless of who wins
    // initiative. No nonterminal estimate should affect this search.
    const auto late = duelRound(1, 24);
    const MctsBudget budget{30s, 1024};
    const int exact = choose_action(late, 2, budget, DuelSearch::V2);
    for (auto version : {DuelSearch::V3, DuelSearch::V0_4, DuelSearch::V0_5, DuelSearch::V0_6})
        check(choose_action(late, 2, budget, version) == exact,
              "Strategic estimate changed a search reaching the actual final score");

    // Both searches reach settlement within four rounds. No forecast from
    // the intermediate checkpoint should be backed up instead of that score.
    auto deeper = budget;
    deeper.deeperActions = true;
    const auto lastFourRounds = duelRound(11, 22);
    check(planningMargin(lastFourRounds) == planningMargin(publicSearchWorld(lastFourRounds, 13)),
          "Round valuation depends on the hidden draw order");
    State reversed = lastFourRounds;
    std::swap(reversed.players[0], reversed.players[1]);
    reversed.active = 1 - reversed.active;
    for (int& id : reversed.order) id = 1 - id;
    check(std::abs(planningMargin(reversed) + planningMargin(lastFourRounds)) < 1e-8,
          "Round valuation depends on seat numbering");
    const int settled = choose_action(lastFourRounds, 2, deeper, DuelSearch::V0_4);
    for (auto version : {DuelSearch::V0_8, DuelSearch::V0_9, DuelSearch::CatBoost})
        check(choose_action(lastFourRounds, 2, budget, version) == settled,
              "Forecast changed a search that reaches settlement");

    RootTrialStats stats;
    const auto opening = newGame(2, 135);
    choose_action(opening, 2, budget, DuelSearch::V0_6, &stats);
    check(stats.simulations == budget.maxSimulations && !stats.trialVisits && !stats.pairedWorlds,
          "Reserve rollout changed root budget allocation");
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
    check(stats.treeActions == 1 && stats.maxTreeDepth == 1 && !stats.opponentPaths && !stats.nextRoundPaths,
          "Counted a rollout or a previous search as part of the tree");
    const auto lastFour = duelRound(1, 22);
    check(choose_action(lastFour, 2, budget, DuelSearch::V0_5, &stats) ==
          choose_action(lastFour, 2, budget, DuelSearch::V0_4) && stats.pairedWorlds == 0,
          "Settlement should use the existing endgame search");
}

void completeTurnSearch() {
    using namespace std::chrono_literals;
    const MctsBudget budget{30s, 512, DuelHorizon::Tree4, true};
    auto replay = [](State s, const RootTrialStats& stats, int pick) {
        check(!stats.turnPlan.empty() && stats.turnPlan.front() == pick, "Missing winning turn");
        const int actor = s.active, round = s.round;
        for (std::size_t i = 0; i < stats.turnPlan.size(); ++i) {
            const auto actions = legalActions(s);
            apply(s, actions.at(stats.turnPlan[i]));
            const bool ended = s.finished || actor != s.active || round != s.round;
            check(ended == (i + 1 == stats.turnPlan.size()), "Plan did not end exactly at the turn boundary");
        }
    };
    // A one-visit search must follow the same width-six beam as v0.4.
    const auto combo = duelRound(2, 11);
    RootTrialStats stats;
    const int first = choose_action(combo, 2, {30s, 1, DuelHorizon::Tree4, true}, DuelSearch::V0_4, &stats);
    replay(combo, stats, first);
    check(first == choose_action(combo, 2, {30s, 1}, DuelSearch::V0_4) &&
          stats.turnPlan.size() >= 4 && stats.treeActions == static_cast<int>(stats.turnPlan.size()) &&
          stats.turnDepthCounts == std::vector<int>({0, 1}) && !stats.opponentTurnPaths,
          "A single turn lost its combo or counted rollout moves");

    // A partial turn can start with a free action. Even retaining initiative
    // across a phase boundary ends this player's turn.
    auto s = newGame(2, 37);
    s.round = 5;
    s.turnIndex = 1;
    s.active = s.order.back();
    auto& player = s.players[s.active];
    player.ships = 3;
    player.used.fill(true);
    player.silver = 2;
    s.effect = Effect::Castle;
    const int pick = choose_action(s, 2, budget, DuelSearch::V0_4, &stats);
    replay(s, stats, pick);
    check(stats.treePhaseEnds == budget.maxSimulations && stats.turnDepthCounts.at(0) == 0 &&
          stats.turnPlan.size() >= 2 && !stats.reusedReveals, "Lost a free action or purchase decision");
    auto hidden = s;
    hidden.rng.seed(43);
    for (auto& bag : hidden.bags) std::reverse(bag.begin(), bag.end());
    std::reverse(hidden.goodsBag.begin(), hidden.goodsBag.end());
    RootTrialStats repeat;
    check(pick == choose_action(hidden, 2, budget, DuelSearch::V0_4, &repeat) &&
          stats.turnPlan == repeat.turnPlan && stats.turnDepthCounts == repeat.turnDepthCounts &&
          stats.treeActions == repeat.treeActions, "Turn plans read unrevealed supply or dice");
}

void widenedRoundReveals() {
    using namespace std::chrono_literals;
    // Two alternatives, both ending the phase. A fresh market is very
    // unlikely to recur on its own. Each replay must revisit a tree node.
    State s = newGame(2, 37);
    s.turnIndex = 1;
    s.active = s.order.back();
    s.round = 5;
    auto& p = s.players[s.active];
    p.used[0] = true;
    p.workers = p.silver = 0;
    p.goods.fill(0);
    p.goods[p.dice[1] - 1] = 1;
    for (auto& depot : s.depots) depot.clear();
    check(legalActions(s).size() == 2, "Expected only sale and recruitment");
    RootTrialStats original, widened;
    const int a = choose_action(s, 2, {30s, 8}, DuelSearch::V0_4, &original);
    const int b = choose_action(s, 2, {30s, 8}, DuelSearch::V0_7, &widened);
    check(a == b && original.treeActions == widened.treeActions && !widened.reusedReveals,
          "Reused a chance sample before the initial independent draws");
    choose_action(s, 2, {30s, 512}, DuelSearch::V0_4, &original);
    const int pick = choose_action(s, 2, {30s, 512}, DuelSearch::V0_7, &widened);
    // One initial rollout per edge precedes the pool. The number of
    // independent draws is largest when the two edges split visits evenly.
    const int draws = widened.simulations - widened.reusedReveals;
    check(!original.reusedReveals && widened.simulations == 512 &&
          draws >= std::ceil(std::sqrt(8 * 510)) && draws <= 2 + 2 * std::ceil(std::sqrt(8 * 256)),
          "The two chance pools did not widen with the number of visits");
    check(widened.nextRoundPaths >= widened.reusedReveals &&
          widened.nextRoundPaths > original.nextRoundPaths && widened.treeActions > original.treeActions,
          "Replaying a market did not extend the search tree");
    State hidden = s;
    hidden.rng.seed(615);
    for (auto& bag : hidden.bags) std::reverse(bag.begin(), bag.end());
    std::reverse(hidden.goodsBag.begin(), hidden.goodsBag.end());
    RootTrialStats repeat;
    check(choose_action(hidden, 2, {30s, 512}, DuelSearch::V0_7, &repeat) == pick &&
          repeat.treeActions == widened.treeActions && repeat.reusedReveals == widened.reusedReveals &&
          repeat.nextRoundDepthCounts == widened.nextRoundDepthCounts &&
          repeat.nextRoundNewMoves == widened.nextRoundNewMoves,
          "Hidden supply, live dice or a previous pool influenced the search");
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
        auto deep = budget;
        deep.deepActions = true;
        RootTrialStats left, right;
        const auto originalDice = a.players[a.active].dice;
        auto pure = budget;
        pure.pureMcts = true;
        const int action = choose_action(a, 2, pure, DuelSearch::CatBoost, &left);
        check(action == choose_action(b, 2, pure, DuelSearch::CatBoost, &right) &&
              action == choose_action(a, 2, pure, DuelSearch::CatBoost) &&
              left.simulations == pure.maxSimulations && left.reusedReveals == 0 &&
              left.rootVisited == static_cast<int>(legalActions(a).size()) &&
              left.nextRoundTurnDepthCounts == right.nextRoundTurnDepthCounts &&
              left.treeActions == right.treeActions && a.players[a.active].dice == originalDice,
              "Pure MCTS used hidden information or changed the current dice");
        check(choose_action(a, 2, deep, DuelSearch::V0_4, &left) ==
              choose_action(b, 2, deep, DuelSearch::V0_4, &right) &&
              left.branchingDecisions == right.branchingDecisions &&
              left.nextRoundDepthCounts == right.nextRoundDepthCounts &&
              left.turnDepthCounts == right.turnDepthCounts &&
              a.players[a.active].dice == originalDice && left.reusedReveals == 0,
              "Deep search changed live dice or read hidden supply at a phase boundary");
        auto focused = budget;
        focused.deeperActions = true;
        const int choice = choose_action(a, 2, focused, DuelSearch::V0_4, &left);
        check(choice == choose_action(b, 2, focused, DuelSearch::V0_4, &right) &&
              choice == choose_action(a, 2, focused, DuelSearch::V0_4) &&
              left.firstReplays > 0 && left.firstReplays <= 3 * left.simulations / 4 &&
              left.firstReplays == right.firstReplays && left.reusedReveals == right.reusedReveals &&
              left.nextRoundCompared == right.nextRoundCompared &&
              left.nextRoundDepthCounts == right.nextRoundDepthCounts &&
              left.turnDepthCounts == right.turnDepthCounts &&
              a.players[a.active].dice == originalDice,
              "Repeated public reveals depended on hidden supply, live dice or statistics");
        for (auto version : {DuelSearch::V1, DuelSearch::V2, DuelSearch::V3, DuelSearch::V0_4, DuelSearch::V0_5,
                             DuelSearch::V0_6, DuelSearch::V0_7, DuelSearch::V0_8, DuelSearch::V0_9,
                             DuelSearch::CatBoost})
            check(choose_action(a, 2, budget, version) == choose_action(b, 2, budget, version),
                  "Duel search used the hidden bag order at a phase change");
        auto tuned = budget;
        tuned.tuning = {60, 80, 4, 6};
        check(choose_action(a, 2, tuned, DuelSearch::V0_9, &left) ==
              choose_action(b, 2, tuned, DuelSearch::V0_9, &right) &&
              left.firstReplays == right.firstReplays && left.turnDepthCounts == right.turnDepthCounts &&
              a.players[a.active].dice == originalDice, "Tuned forecasts depend on hidden information");
        tuned.futureTurns = FutureTurns::Standard;
        const int future = choose_action(a, 2, tuned, DuelSearch::CatBoost, &left);
        check(future == choose_action(b, 2, tuned, DuelSearch::CatBoost, &right) &&
              future == choose_action(a, 2, tuned, DuelSearch::CatBoost) &&
              left.nextRoundCompared > 0 && left.nextRoundCompared == right.nextRoundCompared &&
              left.thirdRoundPaths == right.thirdRoundPaths &&
              left.thirdRoundCompared == right.thirdRoundCompared &&
              left.nextRoundTurnDepthCounts == right.nextRoundTurnDepthCounts &&
              left.turnPlan.empty() && a.players[a.active].dice == originalDice,
              "Future turn plans depended on hidden information or altered the root turn");
        tuned.futureTurns = FutureTurns::Layered;
        const int layered = choose_action(a, 2, tuned, DuelSearch::CatBoost, &left);
        check(layered == choose_action(b, 2, tuned, DuelSearch::CatBoost, &right) &&
              layered == choose_action(a, 2, tuned, DuelSearch::CatBoost) &&
              left.reusedReveals == right.reusedReveals && left.reusedReveals > left.firstReplays &&
              left.reusedProjections > 0 && left.reusedProjections == left.thirdRoundPaths &&
              left.reusedProjections == right.reusedProjections &&
              left.fourthRoundCompared == right.fourthRoundCompared &&
              left.nextRoundTurnDepthCounts == right.nextRoundTurnDepthCounts &&
              a.players[a.active].dice == originalDice,
              "Layered search leaked a future draw or changed the current dice");
        auto wider = tuned;
        wider.turnBeam = 8;
        wider.turnPace = TurnPace::Every64;
        const int wide = choose_action(a, 2, wider, DuelSearch::CatBoost, &left);
        check(wide == choose_action(b, 2, wider, DuelSearch::CatBoost, &right) &&
              wide == choose_action(a, 2, wider, DuelSearch::CatBoost) &&
              left.turnExtraTried == right.turnExtraTried && left.turnExtraLeaders == right.turnExtraLeaders &&
              left.nextRoundTurnDepthCounts == right.nextRoundTurnDepthCounts &&
              a.players[a.active].dice == originalDice,
              "Wider planning used hidden supply or changed when collecting search statistics");
        tuned.futureTurns = FutureTurns::Adaptive;
        tuned.maxSimulations = 8192;
        const int adaptive = choose_action(a, 2, tuned, DuelSearch::CatBoost, &left);
        check(adaptive == choose_action(b, 2, tuned, DuelSearch::CatBoost, &right) &&
              adaptive == choose_action(a, 2, tuned, DuelSearch::CatBoost) &&
              left.turnBeamNodes[1] > 0 && left.turnBeamTried[1] > 0 &&
              left.turnBeamNodes == right.turnBeamNodes && left.turnBeamAdded == right.turnBeamAdded &&
              left.turnBeamTried == right.turnBeamTried && left.turnBeamLeaders == right.turnBeamLeaders &&
              left.nextRoundTurnDepthCounts == right.nextRoundTurnDepthCounts &&
              left.reusedReveals == right.reusedReveals && left.turnPlan.empty() &&
              a.players[a.active].dice == originalDice,
              "Adaptive turns lost a path, read hidden information or changed the current roll");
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
        if (s.round == 5 && s.turnIndex + 1 == static_cast<int>(s.players.size())) {
            State preview = s;
            const bool pending = applyBeforeReveal(preview, move);
            check(pending == (next.phase != s.phase) && next.finished == preview.finished,
                  "Incorrect phase boundary in candidate preview");
            check(preview.rng == s.rng && preview.goodsBag == s.goodsBag && preview.phaseGoods == s.phaseGoods,
                  "One-step preview revealed hidden information");
            check(preview.order == next.order && preview.active == next.active &&
                  heuristicPlayerValue(preview, s.active) == scores.back(),
                  "Phase preview disagrees with full income, turn order or scoring");
        }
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
    for (auto version : {DuelSearch::V3, DuelSearch::V0_4, DuelSearch::V0_5, DuelSearch::V0_6, DuelSearch::V0_7,
                         DuelSearch::V0_8, DuelSearch::V0_9, DuelSearch::CatBoost}) {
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

void estateGeometry() {
    for (int map = 1; map <= boardCount; ++map) {
        const auto& cells = board(map);
        std::vector<int> castles;
        for (int i = 0; i < 37; ++i) if (cells[i].color == Color::Castle) castles.push_back(i);
        check(cells.size() == 37 && castles.size() == 4, "Estate has an invalid terrain layout");
        const auto& index = boardIndex(map);
        std::array<int, 6> counts{};
        std::size_t groupIndex = 0;
        for (int i = 0; i < 37; ++i) {
            ++counts[static_cast<int>(cells[i].color)];
            const auto& component = regions(map)[i];
            CellMask adjacent = 0;
            for (int n : neighbors()[i]) adjacent |= cellBit(n);
            CellMask region = 0;
            for (int n : component) region |= cellBit(n);
            check(index.region[i] == region, "Incorrect cached region mask");
            check(index.adjacent[i] == adjacent && index.head[i] == component.front() &&
                  index.size[i] == static_cast<int>(component.size()), "Incorrect cached board geometry");
            for (int color = 0; color < 6; ++color)
                check(bool(index.colors[color] & cellBit(i)) == (color == static_cast<int>(cells[i].color)),
                      "Incorrect indexed terrain");
            check(std::find(component.begin(), component.end(), i) != component.end(), "Region omitted its own cell");
            for (int member : component) check(cells[member].color == cells[i].color, "Region crosses a terrain boundary");
            for (int neighbor : neighbors()[i]) if (cells[i].color == cells[neighbor].color)
                check(std::find(component.begin(), component.end(), neighbor) != component.end(), "Same-color region was split");
            if (component.front() != i) continue;
            const auto& group = index.groups.at(groupIndex++);
            check(group.head == i && group.color == cells[i].color, "Region order or terrain changed");
            // Check each radius independently using axial hex distances.
            for (int source = 0; source < 37; ++source) {
                int nearest = 37;
                for (int member : component) {
                    const int q = cells[source].q - cells[member].q;
                    const int r = cells[source].r - cells[member].r;
                    nearest = std::min(nearest, (std::abs(q) + std::abs(r) + std::abs(q + r)) / 2);
                }
                for (int d = 1; d <= 6; ++d)
                    check(bool(group.within[d - 1] & cellBit(source)) == (nearest <= d), "Wrong region distance mask");
            }
        }
        check(groupIndex == index.groups.size() && counts == index.colorSize, "Incorrect region or color totals");
        check(counts == std::array<int,6>{4,6,3,6,12,6}, "Unexpected estate terrain distribution");
        for (int i : expertCastleStarts(map)) check(cells.at(i).color == Color::Castle, "Illegal automatic start");
        State s = newGame(2, 1234, {map, map}, {castles.front(), castles.back()});
        for (int seat = 0; seat < 2; ++seat) {
            const int start = seat == 0 ? castles.front() : castles.back();
            check(s.players[seat].map == map && s.players[seat].estate[start] &&
                  s.players[seat].estate[start]->color == Color::Castle, "Chosen starting castle was not honored");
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
              "Mine region or color completion was scored using a different estate");
    }
}

void indexedPlacements() {
    // Compare every bit against the single-cell rule while growing the
    // estate. Knowledge 1 can lift a city restriction without rebuilding it.
    for (int map = 1; map <= boardCount; ++map) {
        Player p;
        p.map = map;
        PlacementIndex index(boardIndex(map));
        for (int step = 0; step < 37; ++step) {
            const int cell = (step * 13 + map) % 37;
            const Color terrain = board(map)[cell].color;
            const Tile tile = step % 7 == 3 ? Tile{Color::Inn}
                : Tile{terrain, terrain == Color::Building ? 1 + step % Crane : 1};
            p.estate[cell] = tile;
            index.add(cell, tile);
            for (bool allowDuplicates : {false, true}) {
                p.knowledge[1] = allowDuplicates;
                for (int i = 0; i < 37; ++i) {
                    const auto color = board(map)[i].color;
                    for (int kind = 0; kind <= (color == Color::Building ? Crane : 1); ++kind) {
                        const Tile candidate = kind ? Tile{color, kind} : Tile{Color::Inn};
                        const bool open = index.open & index.allowed(p, candidate) & cellBit(i);
                        check(open == canPlaceTile(p, candidate, i), "Incremental placement mask disagrees with rules");
                    }
                }
            }
        }
    }
}

void acquisitionScores() {
    State s = newGame(2, 123);
    auto& p = s.players[s.active];
    p.dice = {1, 1};
    p.workers = 3;
    p.silver = 2;
    p.knowledge[6] = true;
    const Tile house{Color::Building, BoardingHouse}, hall{Color::Building, CityHall};
    s.depots[0] = {house, hall};
    s.depots[1] = {house, Tile{Color::Ship}};
    // The same tiles can be taken at different worker costs or bought.
    // Reverse the list to exercise ties, nonconsecutive discards and die 1.
    for (int count = 1; count <= 3; ++count) {
        p.storage.push_back(count == 1 ? hall : house);
        for (Effect effect : {Effect::None, Effect::Castle, Effect::Workshop}) {
            s.effect = effect;
            auto moves = legalActions(s);
            checkCandidateOrder(s, moves);
            std::reverse(moves.begin(), moves.end());
            std::stable_sort(moves.begin(), moves.end(), [](const Action& a, const Action& b) {
                return a.discard < b.discard;
            });
            checkCandidateOrder(s, moves);
        }
    }
    s.effect = Effect::None;
    s.phase = s.round = 5;
    p.used[0] = true;
    checkCandidateOrder(s, legalActions(s));
}

void estateProgressValues() {
    for (int map = 1; map <= 9; ++map) {
        const int players = 2 + (map - 1) % 3;
        State s = newGame(players, 123, std::vector<int>(players, map));
        auto& p = s.players[s.active];
        p.estate.fill(std::nullopt);
        p.goods.fill(0);
        s.phase = 5;
        for (int dice = 0; dice <= 4; ++dice) {
            s.round = dice <= 2 ? 5 : 4;
            p.used = {dice == 0 || dice % 2 == 1, dice == 0};
            const double empty = heuristicPlayerValue(s, s.active);
            for (int n = 1; n <= goodsPerType; ++n) {
                p.goods[0] = n;
                const double extra = n + ((n - 1) * 0.75 + 0.25) * (players - 1) * std::min(1.0, dice / 3.0);
                check(std::abs(heuristicPlayerValue(s, s.active) - empty - extra) < 1e-10,
                      "Goods discount changed with quantity, player count or remaining dice");
            }
            p.goods[0] = 0;
        }

        // Fill cities backwards so each head can be both open and the
        // representative of a partial region, then close it completely.
        s.phase = s.round = 1;
        p.used.fill(false);
        const double empty = heuristicPlayerValue(s, s.active);
        int built = 0;
        for (int i = 36; i >= 0; --i) {
            if (board(map)[i].color != Color::Building) continue;
            const auto& city = regions(map)[i];
            const auto pos = std::find(city.begin(), city.end(), i);
            p.estate[i] = Tile{Color::Building, 1 + static_cast<int>(pos - city.begin())};
            double expected = empty + 1.25 * ++built;
            for (int cell = 0; cell < 37; ++cell) {
                const auto& region = regions(map)[cell];
                if (region.front() == cell) {
                    const int size = static_cast<int>(region.size());
                    const int filled = std::count_if(region.begin(), region.end(), [&](int n) { return bool(p.estate[n]); });
                    const double fraction = double(filled) / size;
                    if (filled && filled < size)
                        expected += 0.65 * (size * (size + 1) / 2 + 10) * fraction * fraction;
                }
                const auto& around = neighbors()[cell];
                if (!p.estate[cell] && std::any_of(around.begin(), around.end(), [&](int n) { return bool(p.estate[n]); }))
                    expected += 0.20;
            }
            check(std::abs(heuristicPlayerValue(s, s.active) - expected) < 1e-10, "Region or open cell miscounted");
        }
    }
}

void reserveValues() {
    State s = newGame(2, 123);
    auto& p = s.players[s.active];
    const double empty = heuristicPlayerValue(s, s.active);
    auto stock = [&](std::initializer_list<Tile> tiles) {
        p.storage = tiles;
        return heuristicPlayerValue(s, s.active) - empty;
    };
    const Tile mine{Color::Mine}, ship{Color::Ship}, knowledge{Color::Knowledge, 8};
    // Only one mine site borders the central castle. The other two mines
    // must wait, each worth 0.65 with all 50 dice still available.
    const double mineValue = stock({mine});
    check(std::abs(stock({mine, mine, mine}) - (mineValue + 0.70 * 0.65 + 0.45 * 0.65)) < 1e-10,
          "Three tiles claimed the same mine site");
    std::array<double, 3> values{mineValue, stock({ship}), stock({knowledge})};
    std::sort(values.begin(), values.end());
    const double expected = values[2] + 0.70 * values[1] + 0.45 * values[0];
    const std::array<Tile, 3> tiles{mine, ship, knowledge};
    std::array<int, 3> order{0, 1, 2};
    do {
        check(std::abs(stock({tiles[order[0]], tiles[order[1]], tiles[order[2]]}) - expected) < 1e-10,
              "Independent reserve values changed with storage order");
    } while (std::next_permutation(order.begin(), order.end()));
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

void expansionRules() {
    for (int flags = 0; flags <= AllExpansions; ++flags) {
        const auto bags = supply(flags);
        const int extra = (flags & NewTiles) != 0, white = (flags & WhiteCastles) != 0;
        check(int(bags[4].size()) == 40 + 6*white && int(bags[5].size()) == 20 + 2*extra + white &&
              int(bags[6].size()) == 40 + 2*extra + 2*white, "Wrong expansion bag sizes");
        State s = newGame(2, 714, {}, {}, flags);
        check(!s.abilityModel && s.expansions == flags && s.depots[6].size() == 4 + unsigned(bool(flags & Inns)),
              "Incorrect opening module selection");
        for (int phase = 2; phase <= 5; ++phase) {
            s.phase = phase;
            revealRound(s);
            check(int(s.depots[6].size()) == 4 + ((flags & Inns) ? phase : 0), "Inn stack replaced or cleared");
        }
    }
    auto place = [](State& s, Tile t, int cell) {
        auto& p = s.players[s.active];
        p.storage = {t};
        p.dice[0] = board(p.map)[cell].die;
        p.used[0] = false;
        apply(s, requireAction(s, [=](Action a){return a.die == 0 && a.kind == Kind::Place && a.cell == cell;}));
    };
    State white = newGame(2, 77, {}, {}, WhiteCastles);
    auto& w = white.players[white.active];
    w.workers = 1;
    white.whiteDie = 1;
    place(white, {Color::Building, WhiteCastle}, 11);
    check(white.effect == Effect::WhiteCastle, "Missing white castle action");
    Player city;
    city.estate[22] = Tile{Color::Building, WhiteCastle};
    check(!canPlaceTile(city, {Color::Building, WhiteCastle}, 23), "Duplicate white castle allowed");
    city.knowledge[1] = true;
    check(canPlaceTile(city, {Color::Building, WhiteCastle}, 23), "Knowledge 1 should allow duplicate white castle");
    check(!hasAction(white, [](Action a){return a.kind == Kind::Take && a.depot == 3;}), "Free white die adjustment");
    apply(white, requireAction(white, [](Action a){
        return a.kind == Kind::Take && a.depot == 5 && a.workers == 1 && a.die == -1;
    }));
    check(w.workers == 0 && !w.used[1] && white.whiteDie == 1 && white.effect == Effect::None,
          "White action spent a natural die or altered white die");
    w.knowledge[29] = true;
    KnowledgeScores detail{};
    check(endPoints(w, &detail).knowledge == 4 && detail[29] == 4, "White castle score and subtotal");

    State crane = newGame(2, 77, {}, {}, NewTiles);
    auto& c = crane.players[crane.active];
    place(crane, {Color::Building, Crane}, 11);
    check(crane.effect == Effect::Crane && legalActions(crane).size() == 9, "Crane must offer eight effects and skip");
    checkCandidateOrder(crane, legalActions(crane));
    State tower = crane;
    ActionReport receipt;
    apply(tower, requireAction(tower, [](Action a){return a.kind == Kind::Copy && a.tile == Watchtower;}), &receipt);
    check(receipt.score == 4 && receipt.points.region == 0, "Copied watchtower must have its own action score");
    apply(crane, requireAction(crane, [](Action a){return a.kind == Kind::Copy && a.tile == Bank;}));
    c.knowledge[16] = c.knowledge[17] = true;
    check(c.silver == 3 && endPoints(c, &detail).knowledge == 4 && detail[16] == 4 &&
          detail[17] == 0 && detail[29] == 0, "Crane copy and one final scoring choice");
    c.knowledge[28] = true;
    for (int i = 0; i < 2; ++i)
        apply(crane, requireAction(crane, [](Action a){return a.kind == Kind::Hire;}));
    check(c.silver == 1 && c.workers == 5 && !c.used[1] && !crane.bought, "Worker exchange consumed a die or purchase");
    auto& other = crane.players[1-crane.active];
    other.knowledge[27] = true;
    check(trackOrder(crane).front() != crane.active && crane.order.front() == crane.active, "Bridge timing");
    ++c.ships;
    check(trackOrder(crane).front() == crane.active, "Bridge must only win ties");

    State hiring = newGame(2, 77, {}, {}, NewTiles);
    auto& payer = hiring.players[hiring.active];
    payer.knowledge[28] = true;
    payer.used[0] = true;
    apply(hiring, requireAction(hiring, [](Action a){ return a.kind == Kind::Workers && a.die == 1; }), &receipt);
    check(hiring.turnIndex == 0 && receipt.workers == 2 && receipt.silver == 0,
          "Keep hiring available after spending the last personal die");
    apply(hiring, requireAction(hiring, [](Action a){ return a.kind == Kind::Hire; }), &receipt);
    check(hiring.turnIndex == 1 && receipt.workers == 2 && receipt.silver == -1,
          "Hiring receipt must record only the exchange before the turn changes");

    State chain = newGame(2, 126, {}, {}, NewTiles | WhiteCastles);
    auto& builder = chain.players[chain.active];
    builder.used[1] = true;
    builder.knowledge[13] = builder.knowledge[14] = builder.knowledge[28] = builder.knowledge[29] = true;
    builder.workers = 0;
    chain.whiteDie = 1;
    place(chain, {Color::Building, Crane}, 11);
    apply(chain, requireAction(chain, [](Action a){ return a.kind == Kind::Copy && a.tile == WhiteCastle; }));
    apply(chain, requireAction(chain, [](Action a){ return a.kind == Kind::Hire; }));
    check(chain.effect == Effect::WhiteCastle && !builder.silver && builder.workers == 2 &&
          endPoints(builder).knowledge == 4, "Hiring should preserve the copied white die and ignore recruit bonuses");
    apply(chain, requireAction(chain, [](Action a){ return a.kind == Kind::Take && a.depot == 2; }));
    check(!builder.workers && builder.storage.size() == 1 && chain.turnIndex == 1,
          "White die action after both personal dice should end the turn");

    State flock = newGame(2, 7, {}, {}, NewTiles);
    auto& farmer = flock.players[flock.active];
    farmer.estate[4] = Tile{Color::Pasture, Cow, 4};
    farmer.estate[9] = Tile{Color::Pasture, Pig, 3};
    place(flock, {Color::Pasture, Geese, 2}, 5);
    check(farmer.score == 6, "Geese should rescore only the highest herd");
    place(flock, {Color::Pasture, Pig, 2}, 10);
    farmer.knowledge[24] = true;
    check(farmer.score == 13 && endPoints(farmer).knowledge == 12, "Geese repeated scoring and species");

    State inn = newGame(2, 111, {}, {}, Inns);
    auto& host = inn.players[inn.active];
    host.silver = 2;
    apply(inn, requireAction(inn, [&](Action a){return a.kind == Kind::Buy && inn.depots[6][a.tile].color == Color::Inn;}));
    check(inn.bought && !host.silver && host.storage.front().color == Color::Inn, "Inn purchase");
    place(inn, {Color::Inn}, 17);
    host.storage = {{Color::Inn}};
    host.workers = 3;
    check(inn.effect == Effect::None && !host.ships && !canPlaceTile(host, {Color::Inn}, 16) &&
          canPlaceTile(host, {Color::Inn}, 19), "Inn placement restriction or ship effect");
    check(!hasAction(inn, [](Action a){return a.kind == Kind::Place && a.cell == 16;}), "Two inns in one area");
    host.estate[15] = Tile{Color::Ship};
    host.storage = {{Color::Ship}};
    auto gain = applyActionEffects(inn, Action{Kind::Place, 1, -1, 0, 16});
    check(gain.region == 20 && host.ships == 1, "Three spaces with an inn should score as four");
    auto mixed = newGame(2, 4, {10,18}, {-2,-2}, AllExpansions);
    check(boardLabel(10) == "10a" && boardLabel(17) == "10h" && boardLabel(18) == "14" &&
          board(18)[0].die == 2 && board(18)[18].die == 3, "Incorrect expansion identifiers or dice");
    mixed.players[0].storage = {{Color::Building, Crane}, {Color::Knowledge, 29}, {Color::Inn}};
    check(std::isfinite(duelTreeCorrection(mixed, planningMargin(mixed))), "Invalid expansion model prediction");
    check(!newGame(2, 4, {10, 1}).abilityModel && !newGame(2, 4).abilityModel,
          "Map choice must not switch the region model back to B");
}

struct Timing {
    int count = 0;
    double totalMs = 0, maxMs = 0;
};

void fullMatch(int count, int seed, bool useAI, std::array<Timing, 3>& timings,
               const std::vector<int>& maps = {}, int expansions = 0) {
    State s = newGame(count, seed, maps, {}, expansions);
    std::mt19937 rng(seed + 13);
    std::array<int, 4> naturalActions{};
    int decisions = 0;
    while (!s.finished) {
        check(++decisions <= 600, "A complete game did not terminate");
        check(s.phase >= 1 && s.phase <= 5 && s.round >= 1 && s.round <= 5, "Calendar out of bounds");
        check(s.active == s.order[s.turnIndex], "Active player disagrees with current order");
        const auto moves = legalActions(s);
        check(!moves.empty(), "A nonterminal position has no moves");
        checkCandidateOrder(s, moves);
        const int level = expansions && count == 2 ? 2 : s.active % 3;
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
                check(p.estate[i]->color == board(p.map)[i].color ||
                    ((expansions & Inns) && p.estate[i]->color == Color::Inn), "Tile on incorrect terrain");
        }
        check(goodsTotal == 42, "Goods lost between hidden stock, depots, players and sales");
    }
    for (int i = 0; i < count; ++i) {
        check(naturalActions[i] == 50, "Wrong natural action count across 25 rounds");
        check(s.players[i].finalPoints.total() == endPoints(s.players[i]).total(), "Wrong final settlement");
    }
    std::vector<Action> reused(1);
    legalActions(s, reused);
    check(reused.empty() && legalActions(s).empty() && choose_action(s) == -1, "Game accepted moves after scoring");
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
        knowledge6Purchases();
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
        reserveLookahead();
        abilityFeatures();
        duelTreeValue();
        advancedInventory();
        advancedMoveEquivalence();
        duelSearchVersions();
        duelEndgame();
        phaseFiveSearch();
        advancedPenultimateSale();
        completeTurnSearch();
        widenedRoundReveals();
        for (int players : {2, 3}) searchInformationBoundary(players);
        hardSearchTimeBudget();
        nominatedRootTrials();
        rootPuctPriors();
        indexedPlacements();
        acquisitionScores();
        estateProgressValues();
        reserveValues();
        competingStorageSites();
        estateGeometry();
        expansionRules();
        for (int count = 2; count <= 4; ++count) {
            for (int seed = 1; seed <= 5; ++seed) fullMatch(count, seed, false, timings);
            fullMatch(count, 711 + count, true, timings);
        }
        fullMatch(4, 201, true, timings, {2, 3, 4, 5});
        fullMatch(4, 202, true, timings, {6, 7, 8, 9});
        fullMatch(2, 361, true, timings, {10,18}, AllExpansions);
        fullMatch(3, 362, true, timings, {11,12,13}, AllExpansions);
        fullMatch(4, 363, true, timings, {14,15,16,17}, AllExpansions);
        std::cout << "Passed rule and information-boundary checks and 24 complete games.\n";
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
