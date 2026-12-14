"""Paired two-player arena for neural beam search and root-guided ISMCTS."""

import argparse
from collections import defaultdict
from functools import lru_cache
import json
from multiprocessing import get_context
from pathlib import Path
import runpy
import subprocess
import time
import numpy as np
import torch

API = runpy.run_path(str(Path(__file__).with_name("graph-policy.py")))


def policy_scores(net, rows):
    states = [API["pack"](r, net.effects, net.entities) for r in rows]
    tensors = API["batch"]([(s, 0) for s in states], "cpu")
    logits, _ = net(*tensors[:5], *tensors[7:])
    return [(scores[:len(obs[-1])], obs[-1]) for scores, obs in zip(logits, states)]


def policy_order(net, rows, width):
    orders = []
    for scores, indices in policy_scores(net, rows):
        order = np.argsort(-scores.numpy(), kind="stable")[:width]
        orders.append([indices[i] for i in order])
    return orders


def puct_move(net, row, mode, exploration, engine):
    # Evaluate the same frozen policy in both arms so inference is budgeted equally.
    (scores, indices), = policy_scores(net, [row])
    probabilities = scores.double().softmax(0).numpy()
    priors = np.zeros(len(row["actions"]))
    priors[indices] = probabilities if mode == "model-puct" else 1 / len(indices)
    print(-8, exploration, *priors.tolist(), file=engine.stdin, flush=True)
    result = json.loads(next(engine.stdout))
    visits = np.asarray(result["visits"])
    top = indices[int(probabilities.argmax())]
    return dict(actions=len(indices), visits=int(visits.sum()), visited=int(np.count_nonzero(visits)),
                model_top_p=float(probabilities.max()), model_top_visits=int(visits[top]),
                chose_model_top=result["choice"] == top)


def leaf_values(net, rows, root_seat):
    values = np.array([r["margin"] for r in rows])
    idx = [i for i, r in enumerate(rows) if not r.get("terminal")]
    if idx:
        states = [API["pack"](rows[i])[:3] for i in idx]
        inputs = [torch.as_tensor(np.array(x)) for x in zip(*states)]
        _, _, ctx = net.encode_state(*inputs)
        sign = np.array([1 if rows[i]["seat"] == root_seat else -1 for i in idx])
        # The training target is the active player's final margin divided by 30.
        predicted = 30 * net.value(ctx).flatten().numpy() * sign
        values[idx] = 0.5 * (values[idx] + predicted)
    return values


def read_batch(engine):
    rows = []
    for line in engine.stdout:
        row = json.loads(line)
        if row.get("end_batch"):
            return rows
        rows.append(row)
    raise EOFError("Probe stopped before its batch delimiter")


def two_ply(net, engine, seat, roots, replies, worlds):
    print(-3, worlds, len(roots), *roots, file=engine.stdin, flush=True)
    children = read_batch(engine)
    live = [r for r in children if not r.get("terminal")]
    if live:
        for order in policy_order(net, live, replies):
            print(len(order), *order, file=engine.stdin)
        engine.stdin.flush()
    leaves = read_batch(engine)
    return rank_roots(children, leaves, leaf_values(net, leaves, seat), seat)


def rank_roots(children, leaves, values, seat):
    by_node = defaultdict(lambda: defaultdict(list))
    for r, v in zip(leaves, values):
        by_node[r["node"]][r["reply"]].append(v)
    by_root = defaultdict(list)
    for child in children:
        if child.get("terminal"):
            value = child["margin"]
        else:
            estimates = [
                np.mean(per_world) for per_world in by_node[child["node"]].values()
            ]
            value = (max if child["seat"] == seat else min)(estimates)
        by_root[child["parent"]].append(value)
    return sorted(by_root, key=lambda k: -np.mean(by_root[k]))


@lru_cache(maxsize=1)
def load_policy(weights):
    torch.set_num_threads(1)
    net = API["load_net"](weights)
    if not net.entities:
        raise ValueError("Expected an entity model checkpoint")
    return net


def write_live(path, data):
    temporary = path.with_suffix(".tmp")
    temporary.write_text(json.dumps(data, separators=(",", ":")))
    temporary.replace(path)


@torch.inference_mode()
def play(job):
    args, i = job
    hand_control = args.mode == "heuristic-trials" and args.opponent == "mcts"
    net = None if hand_control else load_policy(args.weights)
    seed, seat = args.seed + i // 2, i % 2
    engine_seat = seat if args.opponent == "mcts" else -2
    feature_mask = 192 if hand_control else 255
    if net and net.mobility:
        feature_mask |= (1 << (9 + seat)) if engine_seat != -2 else (3 << 9)
    if args.live_dir:
        feature_mask |= 256
        live_path = args.live_dir / f"game-{i+1:03d}.json"
        live = dict(game=i+1, seed=seed, seats=[seat, 1-seat], scores=[0, 0],
                    phase=1, round=1, steps=0, finished=False, roundScores=[])
        write_live(live_path, live)
    command = [str(args.engine), str(seed), str(engine_seat), str(args.ms), str(feature_mask)]
    if args.opponent_ms is not None:
        command.append(str(args.opponent_ms))
    changed = decisions = 0
    trial_stats = []
    puct_stats = [[], []]
    with subprocess.Popen(
        command,
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        text=True,
        bufsize=1,
    ) as engine:
        try:
            for line in engine.stdout:
                row = json.loads(line)
                if row.get("live"):
                    scores = [row["scores"][seat], row["scores"][1-seat]]
                    live.update(scores=scores, phase=row["phase"], round=row["round"],
                                active=int(row["active"] != seat), steps=live["steps"]+1)
                    if row["round_ended"]:
                        live["roundScores"].append(scores)
                    write_live(live_path, live)
                    continue
                if "winner" in row:
                    if engine.wait() != 0:
                        raise RuntimeError("engine failed")
                    if args.live_dir:
                        live.update(finished=True, phase=5, round=5, winner=int(row["winner"] != seat),
                                    scores=[row["scores"][seat], row["scores"][1-seat]],
                                    roundScores=[[r[seat], r[1-seat]] for r in row["round_scores"]])
                        write_live(live_path, live)
                    return dict(
                        seed=seed,
                        seat=seat,
                        won=int(row["winner"] == seat),
                        scores=[row["scores"][seat], row["scores"][1 - seat]],
                        rounds=[[r[seat], r[1 - seat]] for r in row["round_scores"]],
                        decision_us=[
                            row["decision_us"][seat],
                            row["decision_us"][1 - seat],
                        ],
                        reranked=changed,
                        decisions=decisions,
                        **({"trial_stats": trial_stats} if trial_stats else {}),
                        **({"puct_stats": [puct_stats[seat], puct_stats[1-seat]]} if any(puct_stats) else {}),
                    )
                mode = args.mode if row["seat"] == seat else args.opponent
                if mode in ("model-puct", "uniform-puct"):
                    puct_stats[row["seat"]].append(puct_move(net, row, mode, args.cpuct, engine))
                    continue
                if mode in ("model-trials", "heuristic-trials"):
                    if mode == "model-trials":
                        nominees = policy_order(net, [row], args.width)[0]
                        print(-6, args.trials, len(nominees), *nominees, file=engine.stdin, flush=True)
                    else:
                        print(-7, args.trials, args.width, file=engine.stdin, flush=True)
                    trial_stats.append(json.loads(next(engine.stdout)))
                    continue
                roots = policy_order(net, [row], args.width)[0]
                if mode in ("beam", "hybrid"):
                    order = two_ply(net, engine, seat, roots, args.replies, args.worlds)
                    changed += int(order[0] != roots[0])
                    decisions += 1
                else:
                    order = roots
                if mode in ("hybrid", "root"):
                    # The root-only control promotes the first policy move and lets
                    # the native heuristic supply all subsequent candidates.
                    priority = order if mode == "hybrid" else order[:1]
                    print(-4, len(priority), *priority, file=engine.stdin, flush=True)
                else:
                    print(order[0], file=engine.stdin, flush=True)
            raise RuntimeError("missing terminal result")
        finally:
            if engine.poll() is None:
                engine.kill()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for k in ("engine", "out"):
        parser.add_argument("--" + k, type=Path, required=True)
    parser.add_argument("--weights", type=Path, help="Entity model checkpoint for any neural player")
    parser.add_argument("--live-dir", type=Path, help="New or empty directory for live scoreboard files")
    parser.add_argument(
        "--mode", choices=("greedy", "beam", "root", "hybrid", "model-trials", "heuristic-trials", "model-puct", "uniform-puct"), default="beam"
    )
    parser.add_argument("--opponent", choices=("greedy", "mcts", "uniform-puct"), default="mcts")
    parser.add_argument("--cpuct", type=float, default=5.0, help="Root PUCT exploration constant in victory points")
    parser.add_argument("--games", type=int, default=40)
    parser.add_argument("--jobs", type=int, default=4)
    parser.add_argument("--seed", type=int, default=18700000)
    parser.add_argument("--width", type=int, help="Number of nominees (default: 8 for trials, otherwise 3)")
    parser.add_argument("--trials", type=int, default=4, help="Initial paired visits per nominee")
    parser.add_argument("--replies", type=int, default=2)
    parser.add_argument("--worlds", type=int, default=2)
    parser.add_argument("--ms", type=int, default=100)
    parser.add_argument("--opponent-ms", type=int, help="Override the native MCTS opponent's budget (default: --ms)")
    args = parser.parse_args()
    if not np.isfinite(args.cpuct) or args.cpuct <= 0:
        parser.error("--cpuct must be finite and positive")
    if args.weights is None and (args.mode != "heuristic-trials" or args.opponent != "mcts"):
        parser.error("--weights is required for a neural player")
    if args.width is None:
        args.width = 8 if args.mode in ("model-trials", "heuristic-trials") else 3
    if args.opponent_ms is not None and (args.opponent != "mcts" or args.opponent_ms < 1):
        parser.error("--opponent-ms requires --opponent mcts and a positive budget")
    if (
        args.games % 2
        or min(args.games, args.jobs, args.width, args.replies, args.worlds, args.ms, args.trials)
        < 1
        or args.worlds > 16
    ):
        parser.error("expected positive settings, paired games and at most 16 worlds")
    args.engine = args.engine.resolve()
    args.out.mkdir(exist_ok=True, parents=True)
    if args.live_dir:
        args.live_dir.mkdir(exist_ok=True, parents=True)
        if any(args.live_dir.iterdir()):
            parser.error("--live-dir must be empty for a new match")
        labels = {"model-puct":"模型先验 PUCT", "uniform-puct":"均匀先验 PUCT", "mcts":"原版 ISMCTS"}
        manifest = dict(totalGames=args.games, firstSeed=args.seed, budgetMs=args.ms,
                        opponentBudgetMs=args.opponent_ms or args.ms, cpuct=args.cpuct, status="running",
                        players=[labels.get(k, k) for k in (args.mode,args.opponent)], started=time.time())
        write_live(args.live_dir / "match.json", manifest)
    try:
        with get_context("spawn").Pool(args.jobs) as pool:
            results = list(pool.imap_unordered(play, ((args, i) for i in range(args.games))))
    except BaseException as error:
        if args.live_dir:
            write_live(args.live_dir / "match.json", {**manifest, "status":"error", "error":str(error)})
        raise
    results.sort(key=lambda r: (r["seed"], r["seat"]))
    scores = np.array([r["scores"] for r in results])
    times = np.concatenate([r["decision_us"][0] for r in results]) / 1000
    differences = (scores[:, 0] - scores[:, 1]).reshape(-1, 2).mean(1)
    sample = (
        np.random.default_rng(53).choice(differences, (10000, len(differences))).mean(1)
    )
    summary = dict(
        mode=args.mode,
        opponent=args.opponent,
        seed=args.seed,
        games=args.games,
        wins=sum(r["won"] for r in results),
        scores=scores.mean(0).tolist(),
        margin=float(differences.mean()),
        paired_margin_ci95=np.percentile(sample, [2.5, 97.5]).tolist(),
        decision_ms_p50=float(np.median(times)),
        decision_ms_p95=float(np.percentile(times, 95)),
        decision_ms_mean=float(times.mean()),
        over_110ms=float(np.mean(times > 110)),
        changed=sum(r["reranked"] for r in results),
        searched=sum(r["decisions"] for r in results),
        root_width=args.width,
        reply_width=args.replies,
        worlds=args.worlds,
        budget_ms=args.ms,
        opponent_budget_ms=(args.opponent_ms or args.ms) if args.opponent in ("mcts", "uniform-puct") else None,
    )
    opponent_name = args.opponent
    if args.mode.endswith("-puct") or args.opponent.endswith("-puct"):
        summary["cpuct"] = args.cpuct
        summary["temperature"] = 1.0
    if args.mode in ("model-trials", "heuristic-trials"):
        trial_rows = [d for game in results for d in game["trial_stats"]]
        summary["trials_per_candidate"] = args.trials
        summary["trial_decisions"] = len(trial_rows)
        summary["total_simulations"] = sum(d["simulations"] for d in trial_rows)
        summary["total_trial_visits"] = sum(d["trials"] for d in trial_rows)
        summary["selected_nominee"] = sum(d["selected_nominee"] for d in trial_rows)
    if args.opponent_ms is not None and args.opponent_ms != args.ms:
        opponent_name += f"-{args.opponent_ms}ms"
    path = args.out / (args.mode + "-vs-" + opponent_name + ".json")
    tmp = path.with_suffix(".tmp")
    tmp.write_text(json.dumps(dict(summary=summary, games=results)) + "\n")
    tmp.replace(path)
    if args.live_dir:
        write_live(args.live_dir / "match.json", {**manifest, "status":"finished"})
    print(json.dumps(summary), flush=True)


if __name__ == "__main__":
    main()
