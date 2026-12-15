"""Play paired two-seat games between a frozen fast value model and timed heuristic ISMCTS."""
import argparse
from concurrent.futures import ThreadPoolExecutor, as_completed
from contextlib import contextmanager
import fcntl
import hashlib
import json
import math
import os
from pathlib import Path
import shlex
import statistics
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
OPTIMIZATION = "-O3"
SOURCES = ["scripts/value-arena.cpp", "cpp/data.cpp", "cpp/game.cpp", "cpp/search.cpp",
           "cpp/value_features.cpp", "cpp/value_model.cpp"]
HEADERS = ["cpp/data.hpp", "cpp/game.hpp", "cpp/search.hpp", "cpp/value_model.hpp"]
ACTION_NAMES = ["take", "place", "sell", "workers", "buy", "collect", "skip", "end"]


def atomic_bytes(path, content):
    with tempfile.NamedTemporaryFile(dir=path.parent, suffix=".tmp", delete=False) as tmp:
        try:
            tmp.write(content)
            tmp.flush()
            os.fsync(tmp.fileno())
        except BaseException:
            Path(tmp.name).unlink(missing_ok=True)
            raise
    os.replace(tmp.name, path)


def write_json(path, data):
    atomic_bytes(path, (json.dumps(data, ensure_ascii=False, allow_nan=False) + "\n").encode())


@contextmanager
def exclusive_output(directory):
    with (directory / ".eval.lock").open("a+") as lock:
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            raise SystemExit(f"Evaluation is already running in {directory}")
        yield


def arena_sources():
    files = {name: (ROOT / name).read_bytes() for name in SOURCES + HEADERS}
    fingerprint = hashlib.sha256()
    for name, content in files.items():
        fingerprint.update(name.encode() + b"\0" + hashlib.sha256(content).digest())
    return files, fingerprint.hexdigest()


def build_arena(directory, files, weights, compiler):
    binary = directory / "value-arena"
    if binary.exists():
        return binary
    # Local, immutable build inputs make the checkpoint independent of updates to
    # the training model. The baseline is level 2 and never reads model weights.
    with tempfile.TemporaryDirectory(dir=directory) as tmp:
        workspace = Path(tmp)
        for name, content in files.items():
            (workspace / Path(name).name).write_bytes(content)
        (workspace / "value_weights.hpp").write_bytes(weights)
        flags = ["-std=c++17", OPTIMIZATION, "-I."]
        if sys.platform == "darwin":
            probe = subprocess.run([*compiler, "-std=c++17", "-x", "c++", "-E", "-"],
                                   input=b"#include <array>\n", capture_output=True)
            if probe.returncode != 0:
                sdk = subprocess.check_output(["xcrun", "--show-sdk-path"], text=True).strip()
                flags.extend(["-isystem", str(Path(sdk) / "usr/include/c++/v1")])
        subprocess.run([*compiler, *flags, *[Path(n).name for n in SOURCES], "-o", "value-arena"],
                       cwd=workspace, check=True)
        os.replace(workspace / "value-arena", binary)
    return binary


def validate_game(game, seed, seat):
    scores = game["scores"]
    if game["seed"] != seed or game["candidate_seat"] != seat or game["winner"] not in (0, 1):
        raise ValueError("Incorrect arena game identity")
    rounds = game["round_scores"]
    if len(rounds) != 25 or any(len(row) != 2 or any(type(s) is not int or s < 0 for s in row)
                                for row in rounds) or scores != rounds[-1]:
        raise ValueError("Missing or inconsistent round scores")
    if scores[game["winner"]] < scores[1 - game["winner"]]:
        raise ValueError("Winner does not match the final score")
    history = game["history"]
    if not history or not all(type(a) is int and a >= 0 for a in history):
        raise ValueError("Invalid action history")
    for counts, times in zip(game["action_counts"], game["search_ms"]):
        if len(counts) != len(ACTION_NAMES) or sum(counts) != len(times) or not times:
            raise ValueError("Missing decision statistics")
    if sum(map(len, game["search_ms"])) != len(history):
        raise ValueError("Incomplete game history")
    return game


def play(binary, directory, time_ms, seed, seat):
    path = directory / f"{seed}-{seat}.json"
    if path.exists():
        return validate_game(json.loads(path.read_bytes()), seed, seat)
    output = subprocess.run([str(binary), str(seed), str(seat), str(time_ms)], check=True,
                            stdout=subprocess.PIPE, text=True)
    game = validate_game(json.loads(output.stdout), seed, seat)
    write_json(path, game)
    return game


def quantile(data, p):
    ordered = sorted(data)
    index = (len(ordered) - 1) * p
    floor = math.floor(index)
    return ordered[floor] + (index - floor) * (ordered[math.ceil(index)] - ordered[floor])


def summarize(games, config):
    wins = [int(g["winner"] == 0) for g in games]
    n, n_seeds = len(wins), len(wins) // 2
    win_rate = statistics.mean(wins)
    margins = [a - b for a, b in (g["scores"] for g in games)]
    # Each opening is one independent seed; its paired win fraction is in [0,1].
    # Hoeffding remains conservative even if a pair always splits or always sweeps.
    win_radius = math.sqrt(math.log(2 / 0.05) / (2 * n_seeds))
    metrics = {
        "games": n, "paired_seeds": n_seeds, "candidate_wins": sum(wins),
        "baseline_wins": n - sum(wins), "win_rate": win_rate,
        "win_rate_ci_low": max(0.0, win_rate - win_radius),
        "win_rate_ci_high": min(1.0, win_rate + win_radius),
        "score_margin_mean": statistics.mean(margins),
        "score_margin_sd": statistics.stdev(margins),
        "seed_pairs_swept": sum(sum(wins[i:i + 2]) == 2 for i in range(0, n, 2)),
        "seed_pairs_split": sum(sum(wins[i:i + 2]) == 1 for i in range(0, n, 2)),
        "seed_pairs_lost": sum(sum(wins[i:i + 2]) == 0 for i in range(0, n, 2)),
    }
    for seat in (0, 1):
        metrics[f"candidate_seat{seat}_win_rate"] = statistics.mean(wins[seat::2])
    for role, label in enumerate(("candidate", "baseline")):
        scores = [g["scores"][role] for g in games]
        times = [t for g in games for t in g["search_ms"][role]]
        metrics[label + "_score_mean"] = statistics.mean(scores)
        metrics[label + "_score_max"] = max(scores)
        metrics[label + "_score_min"] = min(scores)
        metrics[label + "_score_sd"] = statistics.stdev(scores)
        metrics[label + "_search_ms_mean"] = statistics.mean(times)
        metrics[label + "_search_ms_p95"] = quantile(times, .95)
        for q in (10, 50, 90):
            metrics[f"{label}_score_p{q}"] = quantile(scores, q / 100)
        for i, kind in enumerate(ACTION_NAMES):
            metrics[f"{label}_actions_{kind}_mean"] = statistics.mean(g["action_counts"][role][i] for g in games)
    for q in (10, 50, 90):
        metrics[f"score_margin_p{q}"] = quantile(margins, q / 100)
    rounds = []
    for i in range(25):
        pairs = [g["round_scores"][i] for g in games]
        candidate, baseline = map(statistics.mean, zip(*pairs))
        rounds.append({"round": i + 1, "candidate_score_mean": candidate,
                       "baseline_score_mean": baseline, "score_margin_mean": candidate - baseline})
    return {"config": config, "metrics": metrics, "rounds": rounds,
            "win_rate_interval": "95% Hoeffding bound over the paired opening seeds",
            "record_schema": {"roles": ["candidate", "baseline"], "action_order": ACTION_NAMES,
                              "round_25_includes_final_scoring": True}}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--weights", required=True, type=Path)
    parser.add_argument("--output-dir", "--output", required=True, type=Path)
    parser.add_argument("--games", type=int, default=100)
    parser.add_argument("--first-seed", type=int, default=7100000)
    parser.add_argument("--time-ms", type=int, default=100)
    parser.add_argument("--jobs", type=int, default=4)
    args = parser.parse_args()
    if args.games < 2 or args.games % 2 or args.jobs < 1 or not (1 <= args.time_ms <= 60000):
        parser.error("Use a positive even --games count, positive --jobs, and a 1–60000 ms budget")
    if args.first_seed < 0 or args.first_seed + args.games // 2 - 1 > 0xffffffff:
        parser.error("Seed range does not fit uint32")
    output = args.output_dir.resolve()
    output.mkdir(parents=True, exist_ok=True)
    games_dir = output / "games"
    games_dir.mkdir(exist_ok=True)
    compiler = shlex.split(os.environ.get("CXX", "c++"))
    files, source_hash = arena_sources()
    weights = args.weights.read_bytes()
    config = {"weights_sha256": hashlib.sha256(weights).hexdigest(), "engine_sources_sha256": source_hash,
              "compiler": subprocess.check_output([*compiler, "--version"], text=True).splitlines()[0],
              "optimization": OPTIMIZATION,
              "games": args.games, "first_seed": args.first_seed, "baseline_time_ms": args.time_ms,
              "candidate_level": 3, "baseline_level": 2, "maps": [1, 1]}
    with exclusive_output(output):
        manifest = output / "manifest.json"
        if manifest.exists():
            if json.loads(manifest.read_bytes()) != config:
                raise SystemExit("Output already belongs to a different checkpoint or evaluation configuration")
        else:
            if (output / "value-arena").exists() or any(games_dir.iterdir()):
                raise SystemExit("Existing evaluation outputs have no matching manifest")
            write_json(manifest, config)
        binary = build_arena(output, files, weights, compiler)
        with ThreadPoolExecutor(max_workers=args.jobs) as pool:
            futures = [pool.submit(play, binary, games_dir, args.time_ms, args.first_seed + i // 2, i % 2)
                       for i in range(args.games)]
            results = []
            for future in as_completed(futures):
                results.append(future.result())
                if len(results) % 10 == 0 or len(results) == args.games:
                    print(f"Evaluation games: {len(results)}/{args.games}", flush=True)
        results.sort(key=lambda g: (g["seed"], g["candidate_seat"]))
        summary = summarize(results, config)
        write_json(output / "summary.json", summary)
        print(f"Candidate wins {summary['metrics']['candidate_wins']} / {args.games}", flush=True)


if __name__ == "__main__":
    main()
