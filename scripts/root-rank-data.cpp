// Offline only. Share the engine's private heuristics and beam planner without
// adding an alternate search path to the game or collecting any new rollouts.
#include "search.cpp"
#include "tree-policy.hpp"
#include <fstream>
#include <iostream>

namespace burgundy {
namespace {
int cells(CellMask sites) { return __builtin_popcountll(sites); }

struct Fit {
    int slots = 0, open = 0, cost = 4, gain = 0, finish = 0, remaining = 0;
    Fit(const Player& p, const Estate& e, const Tile* t, int phase, int usedDie, bool dice) {
        if (!t) return;
        CellMask sites = e.allowed(p, *t) & ~e.occupied;
        slots = cells(sites);
        open = cells(sites &= e.open);
        for (; sites; sites &= sites - 1) {
            const int i = firstCell(sites);
            const int size = e.board.size[i], filled = e.regionFill[e.board.head[i]];
            remaining = remaining ? std::min(remaining, size - filled) : size - filled;
            gain = std::max(gain, int(100 * lookupRegion(filled, size, phase).gain));
            if (size - filled == 1) ++finish;
            if (dice) for (int d = 0; d < 2; ++d)
                if (!p.used[d] && d != usedDie) cost = std::min(cost, placementWorkerCost(p, d, i));
        }
    }
};

struct Row {
    int id, order;
    double step, turn, visible;
    std::vector<float> f;
};

// The public position is the only input. TurnPlanner::Basic does not use
// the deck or RNG. Supply a blank world to prevent any access to hidden data.
struct Features {
    State root;
    TurnPlanner beam;
    PublicState after, end;
    std::vector<Action> one{Action{}};
    std::vector<Row> rows;

    void extract(const PublicState& s, const std::vector<Action>& legal, bool shared) {
        static_cast<PublicState&>(root) = s;
        const auto& p = s.players[s.active];
        const auto& q = s.players[1 - s.active];
        const auto own = inspect(p), other = inspect(q);
        auto candidates = choices(s, legal, after, true, true);
        // Reproduce the sampler's purchase filter even in builds without root logging.
        if (!shared) candidates.erase(std::remove_if(candidates.begin(), candidates.end(),
            [&](const Candidate& c) {
                const auto& a = legal[c.index];
                if (a.kind != Kind::Buy) return false;
                const auto& tile = s.depots[a.depot][a.tile];
                return terrainFull(own, tile) && terrainFull(other, tile);
            }), candidates.end());
        const int first = representativeMove(root, legal, beam.plan(root, legal, 6, TurnPolicy::Basic));
        const auto best = std::find_if(candidates.begin(), candidates.end(),
                                       [&](const Candidate& c){return c.index == first;});
        const int promote = int(best - candidates.begin());
        const double base = value(s, s.active);
        const int round = (s.phase-1)*5+s.round;
        const auto count = int(candidates.size());
        if (count < 2) throw std::logic_error("not a multi-action root");
        rows.clear();
        for (int i=0; i<count; ++i) {
            const auto& c = candidates[i];
            const auto& a = legal[c.index];
            const int order = promote == count || i > promote ? i : (i == promote ? 0 : i+1);
            const Tile* t = nullptr;
            if (a.kind == Kind::Place) t = &p.storage[a.tile];
            if (a.kind == Kind::Buy || a.kind == Kind::Take) t = &s.depots[a.depot][a.tile];
            const int color = t ? int(t->color) : -1;
            const int type = t ? t->kind : -1;
            const auto* discarded = a.discard >= 0 ? &p.storage[a.discard] : nullptr;
            Fit self(p, own, t, s.phase, a.die, true);
            Fit opp(q, other, t, s.phase, -1, s.turnIndex == 0);
            int supplies = 0, similar = 0, stored = 0, competing = 0;
            if (t) {
                for (auto& depot : s.depots) for (auto& u : depot) {
                    supplies += u.color == t->color;
                    similar += sameTile(*t, u);
                }
                for (auto& u : p.storage) stored += u.color == t->color;
                for (auto& u : q.storage) competing += u.color == t->color;
            }
            int region = 0, filled = 0, linked = 0, openNew = 0;
            if (a.cell >= 0) {
                region = own.board.size[a.cell];
                filled = own.regionFill[own.board.head[a.cell]];
                linked = cells(own.board.adjacent[a.cell] & own.occupied);
                openNew = cells(own.board.adjacent[a.cell] & ~(own.occupied | own.open));
            }
            after = s;
            const auto points = applyActionEffects(after, a);
            const auto& pa = after.players[s.active];
            // Force just the first move, then compare continuations until the
            // end of this player's turn. No opponent search or future dice.
            one[0] = a;
            if (beam.plan(root, one, 3, TurnPolicy::Basic, &end) != 0)
                throw std::logic_error("missing public continuation");
            const auto& pe = end.players[s.active];
            const auto done = inspect(pe);
            const double turn = estateValue(end, s.active, done);
            const double visible = estateValue(end, s.active, done, Links::Visible);
            auto goods = [](const Player& x) {return std::accumulate(x.goods.begin(),x.goods.end(),0);};
            auto largest = [](const Player& x) {return *std::max_element(x.goods.begin(),x.goods.end());};
            auto final = [](const Player& x, const Estate& e) {
                return x.score + endPoints(x, e.buildings, bitCount(e.species)).total();
            };
            const int dieLeft = !pa.used[0] ? pa.dice[0] : !pa.used[1] ? pa.dice[1] : 0;
            const int beforePoints = final(p, own);
            std::vector<float> f;
            f.reserve(96);
            auto add = [&](auto... v) { (f.push_back(static_cast<float>(v)), ...); };
            add(round, s.round, s.turnIndex, int(s.effect), s.expansions, count, remainingDice(s,s.active),
                p.workers, p.silver, p.storage.size(), p.ships - q.ships, p.score-q.score,
                cells(own.occupied), cells(own.open), goods(p), largest(p), s.bought, s.usedKnowledge6);
            add(int(a.kind), a.die >= 0 ? p.dice[a.die] : 0, a.depot, a.workers, dieLeft, a.good,
                a.good >= 0 ? p.goods[a.good] : 0, bitCount(a.mask), a.depot2 >= 0,
                color, type, t ? t->count : 0, a.kind == Kind::Copy ? a.tile : 0,
                t && t->color == Color::Building ? type : 0, t && t->color == Color::Knowledge ? type : 0,
                discarded ? int(discarded->color) : -1, discarded ? discarded->kind : -1);
            add(supplies, similar, stored, competing,
                self.slots, self.open, self.cost, self.gain, self.finish, self.remaining,
                opp.slots, opp.open, opp.cost, opp.gain, opp.finish, opp.remaining,
                region, filled, linked, openNew);
            add(int(after.effect), pa.score-p.score, pa.silver, pa.workers, pa.storage.size(),
                points.region, points.phaseBonus, points.colorBonus, goods(pa)-goods(p), largest(pa));
            add(i, i == promote, c.score-base, c.score-candidates[0].score, candidates[0].score-candidates[1].score,
                turn-base, turn-c.score, visible-turn,
                pe.score-p.score, final(pe,done)-beforePoints, pe.workers, pe.silver,
                pe.ships-p.ships, int(pe.storage.size())-int(p.storage.size()),
                cells(done.occupied)-cells(own.occupied), cells(done.open)-cells(own.open),
                goods(pe)-goods(p), largest(pe), done.mines-own.mines, cells(done.partial));
            rows.push_back({c.index, order, c.score, turn, visible, std::move(f)});
        }
        for (auto key : {&Row::turn, &Row::visible}) {
            double top = -1e30, second = -1e30;
            for (const auto& r : rows) {
                const auto v = r.*key;
                if (v > top) { second=top; top=v; } else second=std::max(second,v);
            }
            for (auto& r : rows) {
                int ahead = 0, tied = 0;
                for (const auto& b : rows) {
                    ahead += b.*key > r.*key + 1e-8;
                    tied += std::abs(b.*key - r.*key) <= 1e-8;
                }
                r.f.insert(r.f.end(), {float(ahead), float(tied), float(r.*key-top), float(top-second)});
            }
        }
        std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b){return a.id < b.id;});
    }
};
}
}

int main(int argc, char** argv) try {
    using namespace burgundy;
    const bool duel = argc == 3 && std::string(argv[2]) == "--duel";
    if (argc != 2 && !duel) throw std::runtime_error("expected output directory [--duel]");
    const std::string dir = std::string(argv[1]) + "/";
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);
    std::ofstream features(dir+"features.bin", std::ios::binary), ids(dir+"ids.bin", std::ios::binary);
    std::ofstream played;
    if (duel) played.open(dir+"played.txt");
    std::string names = R"(round phase_round turn effect expansions count dice workers silver stock ship_lead score_lead
built frontier goods largest bought used6
kind die depot worker_cost remaining_die good sale_size load_types double_depot
color tile_kind herd copy building knowledge discard_color discard_kind
market_color market_identical stored_color opponent_stored
slots open cost gain finish left opponent_slots opponent_open opponent_cost opponent_gain opponent_finish opponent_left
region filled linked new_open
next_effect score_delta next_silver next_workers next_stock region_points phase_bonus color_bonus goods_delta next_largest
step_rank planner_first step_delta step_gap step_lead turn_delta continuation visible_delta
turn_score turn_secured turn_workers turn_silver turn_ships turn_stock turn_build turn_open turn_goods turn_largest turn_mines partial
turn_rank turn_ties turn_gap turn_lead visible_rank visible_ties visible_gap visible_lead)";
    std::ofstream(dir+"fields.txt") << names << '\n';
    std::istringstream fields(names);
    std::string field, expected;
    int columns = 0;
    while (fields >> field) ++columns;
    int group = 0, n = 0;
    Features encoder;
    unsigned seed;
    int m, b, x, y, mask, steps, left, right;
    while (std::cin >> seed >> m >> b >> x >> y >> mask >> steps >> left >> right) {
        auto s = newGame(2, seed, {m,b}, {x,y}, mask);
        for (int step=0; step<steps; ++step) {
            int keep, move;
            const auto legal = legalActions(s);
            if (!(std::cin >> keep) || (!duel && (!(std::cin >> expected) || policy::observation(s, legal) != expected)))
                throw std::runtime_error("public replay mismatch seed " + std::to_string(seed));
            if (keep) {
                // Shared search retains purchases that the single-thread root filters out.
                encoder.extract(s, legal, duel && keep == 2);
                for (const auto& row : encoder.rows) {
                    if (int(row.f.size()) != columns) throw std::runtime_error("column count mismatch");
                    int32_t meta[] = {group, row.id, row.order};
                    ids.write(reinterpret_cast<const char*>(meta), sizeof(meta));
                    features.write(reinterpret_cast<const char*>(row.f.data()), sizeof(float)*columns);
                }
                ++group;
            }
            if (!(std::cin >> move)) throw std::runtime_error("missing action");
            if (duel && keep) {
                played << n << ' ' << step << ' ' << s.active << ' '
                       << representativeMove(s,legal,move) << '\n';
            }
            burgundy::apply(s,legal.at(move));
        }
        if (!s.finished || s.players[0].score != left || s.players[1].score != right || !ids || !features)
            throw std::runtime_error("incomplete game or failed write");
        if (++n % 250 == 0) std::cerr << n << " games, " << group << " decisions\n";
    }
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
