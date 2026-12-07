"""Continuously improve the two-player value net and publish immutable C++ weights."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import copy
import fcntl
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import threading
import time
import traceback

import numpy as np
import torch
from torch import nn

spec = importlib.util.spec_from_file_location("value_training", Path(__file__).with_name("train-value.py"))
base = importlib.util.module_from_spec(spec)
spec.loader.exec_module(base)
ROOT = base.ROOT
TRAIN_SEED = 1000000000
VALID_SEED = 800000000


def atomic_json(path, data):
    tmp = path.with_suffix(path.suffix + ".tmp")
    tmp.write_text(json.dumps(data, indent=2, allow_nan=False) + "\n")
    tmp.replace(path)


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def make_network():
    return nn.Sequential(nn.Linear(len(base.LONG_TERM), base.HIDDEN), nn.ReLU(), nn.Linear(base.HIDDEN, 1))


def configure_from_initial(net, states):
    _, final, hand, raw = base.tensors(states)
    x = raw[:, :, base.LONG_TERM]
    norm = dict(mean=x.mean((0, 1)), deviation=x.std((0, 1)).clamp_min(.05),
                center=(final - hand).mean().item(), scale=max((final - hand).std().item(), 1.))
    # Convert the unnormalized scratch network into the training coordinates
    # without changing its predictions at the transition to the first batch.
    w = net[0].weight.detach().clone()
    with torch.no_grad():
        net[0].weight.copy_(w * norm["deviation"].to(w.device))
        net[0].bias.add_(w @ norm["mean"].to(w.device))
        net[2].weight.div_(norm["scale"])
        net[2].bias.sub_(norm["center"]).div_(norm["scale"])
    return norm, raw.shape[-1]


class StudentGenerator:
    """Recompile only the inference translation unit when the student changes."""

    def __init__(self, path):
        self.work = path
        self.work.mkdir(exist_ok=True)
        self.compiler, self.flags = base.compiler_options()
        self.objects = []
        for name in ["cpp/game.cpp", "cpp/data.cpp", "cpp/search.cpp", "cpp/value_features.cpp",
                     "scripts/generate-value-data.cpp"]:
            obj = self.work / (Path(name).stem + ".o")
            subprocess.run([self.compiler, *self.flags, "-DBURGUNDY_TRAIN_WITH_STUDENT", "-c", name,
                            "-o", str(obj)], cwd=ROOT, check=True)
            self.objects.append(str(obj))
        shutil.copyfile(ROOT / "cpp/value_model.cpp", self.work / "value_model.cpp")

    def link(self, weights):
        shutil.copyfile(weights, self.work / "value_weights.hpp")
        binary = self.work / "generate"
        subprocess.run([self.compiler, *self.flags, str(self.work / "value_model.cpp"), *self.objects,
                        "-o", str(binary)], cwd=ROOT, check=True)
        return binary


def generate(binary, target, first, games, jobs, sims, student, deadline):
    if target.exists():
        return
    target.parent.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(dir=target.parent) as scratch:
        folder = Path(scratch) / "data"
        folder.mkdir()
        # Each subprocess owns complete games and has its own deterministic
        # game seed. Work partitioning changes neither policy nor game RNG.
        width = min(16, max(1, (games + jobs - 1) // jobs))
        spans = [(first + i, min(width, games - i)) for i in range(0, games, width)]
        def collect(span):
            start, count = span
            output = folder / f"{start}-{count}.bin"
            delay = deadline - time.time()
            if delay <= 0:
                raise TimeoutError("Training deadline reached during generation")
            subprocess.run([str(binary), str(start), str(count), str(output), str(sims), str(int(student))],
                           check=True, timeout=delay)
        with ThreadPoolExecutor(max_workers=jobs) as pool:
            list(pool.map(collect, spans))
        folder.rename(target)


def read_positions(folder):
    positions, pairs = [], []
    for path in sorted(folder.glob("*.bin")):
        seed, games = map(int, path.stem.split("-"))
        positions.append(base.read_shard(path, seed, games))
        pairs.append(base.read_shard(Path(str(path) + ".pairs"), seed, games, pairs=True))
    if not positions:
        raise RuntimeError(f"No self-play samples in {folder}")
    return np.concatenate(positions), np.concatenate(pairs)


def tensors(positions, pairs, norm, device):
    phase, final, hand, raw = base.tensors(positions)
    n = raw.shape[-1]
    xr = (raw[:, :, base.LONG_TERM] - norm["mean"]) / norm["deviation"]
    packed = torch.from_numpy(pairs[:, 1:]).reshape(-1, 4, n)
    xp = (packed[:, :, base.LONG_TERM] - norm["mean"]) / norm["deviation"]
    return tuple(t.to(device) for t in (phase, final, hand, xr,
                  torch.from_numpy(pairs[:, 0].copy()), xp))


def score_gap(residuals):
    return (residuals[:, 0] - residuals[:, 1]) - (residuals[:, 2] - residuals[:, 3])


def fit(net, opt, data, norm, args, deadline):
    device = args.device
    _, f, h, x, gap, xp = data
    if not len(gap):
        raise RuntimeError("The replay buffer has no teacher comparisons")
    target = (f - h - norm["center"]) / norm["scale"]
    sums = torch.zeros(4, device=device)
    for _ in range(args.steps_per_generation):
        if time.time() >= deadline:
            raise TimeoutError("Training deadline reached during optimization")
        ix = torch.randint(len(f), (args.batch_size,), device=device)
        pi = torch.randint(len(gap), (args.batch_size,), device=device)
        err = net(x[ix]).squeeze(-1) - target[ix]
        score_loss = err.square().mean() + (err[:, 0] - err[:, 1]).square().mean()
        correction = norm["scale"] * score_gap(net(xp[pi]).squeeze(-1))
        rank_loss = nn.functional.softplus(-(gap[pi] + correction) / 2).mean()
        trust = (correction / 4).square().mean()
        loss = score_loss + .40 * rank_loss + .10 * trust
        opt.zero_grad(set_to_none=True)
        loss.backward()
        torch.nn.utils.clip_grad_norm_(net.parameters(), 5)
        opt.step()
        sums += torch.stack((loss, score_loss, rank_loss, trust)).detach()
    return dict(zip(("train/loss", "train/regression", "train/ranking", "train/local_correction_penalty"),
                    (sums / args.steps_per_generation).tolist()))


@torch.no_grad()
def validate(net, data, norm):
    phase, f, h, x, gap, xp = data
    p = h + norm["center"] + norm["scale"] * net(x).squeeze(-1)
    err = p - f
    margin_err = err[:, 0] - err[:, 1]
    final_lead, pred_lead = f[:, 0] - f[:, 1], p[:, 0] - p[:, 1]
    hand_lead = h[:, 0] - h[:, 1]
    valid = final_lead != 0
    metrics = {
        "validation/score_mae": err.abs().mean().item(),
        "validation/margin_mae": margin_err.abs().mean().item(),
        "validation/hand_margin_mae": (hand_lead - final_lead).abs().mean().item(),
        "validation/margin_rmse": margin_err.square().mean().sqrt().item(),
        "validation/winner_accuracy": (pred_lead[valid].sign() == final_lead[valid].sign()).float().mean().item() if valid.any() else 0.,
    }
    if len(gap):
        pair_lead = gap + norm["scale"] * score_gap(net(xp).squeeze(-1))
        metrics["validation/teacher_pair_accuracy"] = ((pair_lead > 1e-4).float() + .5 * (pair_lead.abs() <= 1e-4).float()).mean().item()
        metrics["validation/rank_loss"] = nn.functional.softplus(-pair_lead / 2).mean().item()
    for i in range(1, 6):
        metrics[f"validation/phase_{i}_score_mae"] = err[phase == i].abs().mean().item()
        metrics[f"validation/phase_{i}_margin_mae"] = margin_err[phase == i].abs().mean().item()
    return metrics


class Milestones:
    """Pin only scheduled weights, independently of the duration of native self-play."""

    def __init__(self, directory, start, interval, deadline):
        self.directory = directory
        self.path = directory / "milestones"
        self.path.mkdir(exist_ok=True)
        self.times = [start]
        for k in range(1, int((deadline - start) / interval) + 1):
            self.times.append(start + interval * k)
        if deadline - self.times[-1] > .001:
            self.times.append(deadline)
        self.index = 0
        self.lock = threading.RLock()
        self.stop = threading.Event()
        self.error = None
        self.thread = threading.Thread(target=self.loop, name="fixed-checkpoints", daemon=True)

    def capture(self):
        with self.lock:
            now = time.time()
            while self.index < len(self.times) and self.times[self.index] <= now:
                i = self.index
                target = self.times[i]
                hpp, manifest = self.path / f"{i}.hpp", self.path / f"{i}.json"
                if manifest.exists():
                    record = json.loads(manifest.read_text())
                    if record["scheduled_unix"] != target or record["sha256"] != sha256(hpp):
                        raise RuntimeError(f"Invalid retained milestone {i}")
                else:
                    live_meta = self.directory / "latest.json"
                    if not live_meta.exists():
                        return
                    record = json.loads(live_meta.read_text())
                    if i and record["updated_unix"] > target:
                        raise RuntimeError(f"Cannot reconstruct historical milestone {i}")
                    live = self.directory / record["weight_path"]
                    if sha256(live) != record["sha256"]:
                        raise RuntimeError("Rolling weights differ from their published digest")
                    temporary = hpp.with_suffix(".tmp")
                    shutil.copyfile(live, temporary)
                    temporary.replace(hpp)
                    record.update(scheduled_unix=target, captured_unix=now,
                                  weight_path=str(hpp.relative_to(self.directory)), milestone=i)
                    atomic_json(manifest, record)
                self.index += 1

    def loop(self):
        try:
            while not self.stop.is_set() and self.index < len(self.times):
                self.capture()
                if self.index < len(self.times):
                    self.stop.wait(max(.02, self.times[self.index] - time.time()))
        except Exception as error:
            self.error = error

    def check(self):
        if self.error:
            raise self.error


def checkpoint(directory, state, net, milestones):
    staged = directory / "latest.pending.hpp"
    base.export(staged, copy.deepcopy(net).cpu(), **state["norm"], feature_count=state["feature_count"])
    state["sha256"] = sha256(staged)
    tmp = directory / "trainer.pt.tmp"
    torch.save(state, tmp)
    with milestones.lock:
        # An interval crossed during optimization or serialization belongs to
        # the network that was actually published at that instant.
        milestones.check()
        milestones.capture()
        tmp.replace(directory / "trainer.pt")
        staged.replace(directory / "latest.hpp")
        publish(directory, state)
        milestones.capture()


def publish(directory, state):
    weights = directory / "latest.hpp"
    if sha256(weights) != state["sha256"]:
        raise RuntimeError("Rolling model failed the digest check")
    meta = {k: state[k] for k in ("generation", "step", "games", "updated_unix", "sha256")}
    meta.update(weight_path="latest.hpp")
    atomic_json(directory / "latest.json", meta)
    atomic_json(directory / "status.json", {"status": "running", **meta})
    event = state["event"]
    metrics = directory / "train_metrics.jsonl"
    # Only an interrupted publication may already have the last record.
    if metrics.exists():
        with metrics.open("rb+") as file:
            end = file.seek(0, os.SEEK_END)
            file.seek(max(0, end - 65536))
            tail = file.read()
            if tail and not tail.endswith(b"\n"):
                at = tail.rfind(b"\n") + 1
                file.truncate(end - len(tail) + at)
                tail = tail[:at]
            if tail and json.loads(tail.splitlines()[-1])["generation"] >= event["generation"]:
                return
    with metrics.open("a") as file:
        file.write(json.dumps(event, allow_nan=False) + "\n")
    print(json.dumps(event, allow_nan=False), flush=True)


def main(args):
    directory = args.run_dir.resolve()
    directory.mkdir(exist_ok=True, parents=True)
    lock = (directory / "train.lock").open("a")
    fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    if args.device.startswith("cuda") and not torch.cuda.is_available():
        raise RuntimeError("CUDA requested but unavailable")
    device = torch.device(args.device)
    torch.empty(1, device=device)
    torch.set_num_threads(min(2, os.cpu_count() or 1))
    cfg = directory / "train_config.json"
    settings = dict(initialization="scratch-zero-residual", model_seed=base.MODEL_SEED,
                    interval_seconds=args.interval_seconds, train_seed=TRAIN_SEED, validation_seed=VALID_SEED,
                    games=args.games_per_generation, validation_games=args.validation_games,
                    replay_generations=args.replay_generations, teacher_simulations=args.teacher_simulations,
                    batch_size=args.batch_size, steps_per_generation=args.steps_per_generation, lr=args.lr)
    if cfg.exists():
        saved = json.loads(cfg.read_text())
        start = saved.pop("started_unix")
        if args.started_unix is not None and args.started_unix != start:
            raise ValueError("Cannot change the schedule origin on restart")
        if settings != saved:
            raise ValueError("Incompatible training configuration for resume")
    else:
        start = args.started_unix if args.started_unix is not None else time.time()
        atomic_json(cfg, {**settings, "started_unix": start})
    deadline = args.deadline_unix if args.deadline_unix is not None else start + args.hours * 3600
    if deadline <= start:
        raise ValueError("Deadline must follow the training start")
    milestones = Milestones(directory, start, args.interval_seconds, deadline)
    store = directory / "trainer.pt"
    torch.manual_seed(base.MODEL_SEED)
    net = make_network()
    nn.init.zeros_(net[2].weight)
    nn.init.zeros_(net[2].bias)
    net.to(device)
    opt = torch.optim.AdamW(net.parameters(), lr=args.lr, weight_decay=.005)
    if store.exists():
        state = torch.load(store, map_location="cpu", weights_only=True)
        net.load_state_dict(state["model"])
        opt.load_state_dict(state["optimizer"])
        weights = directory / "latest.hpp"
        if not weights.exists() or sha256(weights) != state["sha256"]:
            base.export(weights, copy.deepcopy(net).cpu(), **state["norm"], feature_count=state["feature_count"])
        publish(directory, state)
    else:
        now = time.time()
        norm = dict(mean=torch.zeros(len(base.LONG_TERM)), deviation=torch.ones(len(base.LONG_TERM)),
                    center=0., scale=1.)
        # LONG_TERM includes the last schema column. No shipped weights or
        # trajectories are read, including for the initial self-play policy.
        state = dict(generation=0, step=0, games=0, updated_unix=now, norm=norm,
                     feature_count=max(base.LONG_TERM)+1, model=net.state_dict(), optimizer=opt.state_dict())
        state["event"] = dict(generation=0, step=0, elapsed_seconds=now - start,
                              **{"data/total_games": 0, "system/cuda": int(device.type == "cuda")})
        checkpoint(directory, state, net, milestones)
    milestones.capture()
    milestones.thread.start()
    try:
        if time.time() < deadline and (args.max_generations is None or state["generation"] < args.max_generations):
            engine = StudentGenerator(directory / "generator")
            valid_folder = directory / "validation"
            valid_data = None
            while time.time() < deadline and (args.max_generations is None or state["generation"] < args.max_generations):
                milestones.check()
                gen = state["generation"] + 1
                first = TRAIN_SEED + state["games"]
                if first + args.games_per_generation > 2**32:
                    raise RuntimeError("Training seed range exhausted")
                native = engine.link(directory / "latest.hpp")
                generate(native, valid_folder, VALID_SEED, args.validation_games, args.jobs,
                         args.teacher_simulations, False, deadline)
                tick = time.time()
                cache = directory / "replay"
                active = cache / f"gen-{gen:06}"
                generate(native, active, first, args.games_per_generation, args.jobs,
                         args.teacher_simulations, True, deadline)
                positions, pairs = read_positions(active)
                game_scores = positions[positions[:, 5] == 1, 1:3]
                event = {
                    "data/last_seed": first + args.games_per_generation - 1,
                    "data/fresh_positions": len(positions), "data/fresh_preferences": len(pairs),
                    "data/selfplay_score_mean": float(game_scores.mean()),
                    "data/selfplay_score_std": float(game_scores.std()),
                    "system/generation_seconds": time.time() - tick,
                }
                if state["generation"] == 0:
                    norm, width = configure_from_initial(net, positions)
                else:
                    norm, width = state["norm"], state["feature_count"]
                if valid_data is None:
                    valid_data = tensors(*read_positions(valid_folder), norm, device)
                p_buf, q_buf = [positions], [pairs]
                for past in range(max(1, gen - args.replay_generations + 1), gen):
                    prev_p, prev_q = read_positions(cache / f"gen-{past:06}")
                    p_buf.append(prev_p)
                    q_buf.append(prev_q)
                data = tensors(np.concatenate(p_buf), np.concatenate(q_buf), norm, device)
                event["data/replay_positions"] = len(data[0])
                event["data/replay_preferences"] = len(data[-1])
                del p_buf, q_buf, positions, pairs
                torch.manual_seed(base.MODEL_SEED + gen)
                tick = time.time()
                event.update(fit(net, opt, data, norm, args, deadline))
                event.update(validate(net, valid_data, norm))
                event["system/fit_and_validate_seconds"] = time.time() - tick
                if device.type == "cuda":
                    event["system/gpu_allocated_mib"] = torch.cuda.memory_allocated(device) / 2**20
                del data
                now = time.time()
                if now >= deadline:
                    break
                event.update(generation=gen, step=state["step"] + args.steps_per_generation,
                             elapsed_seconds=now-start)
                event["data/total_games"] = state["games"] + args.games_per_generation
                state = dict(generation=gen, step=event["step"], games=event["data/total_games"],
                             updated_unix=now, norm=norm, feature_count=width, model=net.state_dict(),
                             optimizer=opt.state_dict(), event=event)
                checkpoint(directory, state, net, milestones)
                # Delete only our own oldest committed seed batch. Keep enough
                # replay to reproduce the next optimizer update after a restart.
                for folder in cache.glob("gen-*"):
                    if int(folder.name[4:]) <= gen - args.replay_generations:
                        shutil.rmtree(folder)
    except (subprocess.TimeoutExpired, TimeoutError):
        remaining = deadline - time.time()
        if remaining > 1:
            raise
        if remaining > 0:
            time.sleep(remaining)
    finally:
        milestones.stop.set()
        milestones.thread.join()
    milestones.check()
    milestones.capture()
    atomic_json(directory / "status.json", {"status": "finished", **json.loads((directory / "latest.json").read_text())})


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--run-dir", type=Path, required=True)
    parser.add_argument("--device", default="cuda:0")
    parser.add_argument("--hours", type=float, default=12)
    parser.add_argument("--deadline-unix", type=float)
    parser.add_argument("--started-unix", type=float)
    parser.add_argument("--interval-seconds", type=float, default=7200)
    parser.add_argument("--jobs", type=int, default=6)
    parser.add_argument("--games-per-generation", type=int, default=256)
    parser.add_argument("--validation-games", type=int, default=128)
    parser.add_argument("--teacher-simulations", type=int, default=64)
    parser.add_argument("--replay-generations", type=int, default=8)
    parser.add_argument("--steps-per-generation", type=int, default=256)
    parser.add_argument("--batch-size", type=int, default=1024)
    parser.add_argument("--lr", type=float, default=.0002)
    parser.add_argument("--max-generations", type=int, help="Short integration test; omit for a timed run")
    args = parser.parse_args()
    if min(args.jobs, args.games_per_generation, args.validation_games, args.teacher_simulations,
           args.replay_generations, args.steps_per_generation, args.batch_size, args.hours, args.lr, args.interval_seconds) <= 0:
        parser.error("Training counts, duration and rate must be positive")
    try:
        main(args)
    except BlockingIOError:
        raise
    except Exception as error:
        args.run_dir.mkdir(exist_ok=True, parents=True)
        atomic_json(args.run_dir / "status.json", {"status": "failed", "error": str(error)})
        traceback.print_exc()
        raise SystemExit(1)
