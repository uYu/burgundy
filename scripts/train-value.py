"""Train the two-seat, score-valued network. Game inference only needs C++17."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

import numpy as np
import torch
from torch import nn


ROOT = Path(__file__).resolve().parents[1]
SEEDS = {"train": 100000, "validation": 1000000, "test": 3000000}
MODEL_SEED = 20261130
HIDDEN = 32
# Indices follow the documented feature groups in cpp/value_features.cpp.
# The baseline handles die use, purchases, goods, spendable resources, and
# pending effects. The net corrects longer-term estate and tile opportunities.
LONG_TERM = [0, 1, 4, 13, 14, 16, 17, 18, 23, 24, 31,
             *range(32, 44), *range(50, 76), *range(83, 117)]


def compiler_options():
    compiler = os.environ.get("CXX", "c++")
    flags = ["-std=c++17", "-O3", "-Icpp"]
    if sys.platform == "darwin":
        headers = subprocess.run([compiler, "-std=c++17", "-E", "-x", "c++", "-"],
                                 input=b"#include <array>\n", stdout=subprocess.DEVNULL,
                                 stderr=subprocess.DEVNULL)
        if headers.returncode:
            sdk = subprocess.check_output(["xcrun", "--show-sdk-path"], text=True).strip()
            flags += ["-isystem", str(Path(sdk) / "usr/include/c++/v1")]
    return compiler, flags


def build_generator(directory):
    sources = ["scripts/generate-value-data.cpp", "cpp/game.cpp", "cpp/data.cpp",
               "cpp/search.cpp", "cpp/value_features.cpp"]
    dependencies = sources + ["cpp/game.hpp", "cpp/data.hpp", "cpp/search.hpp", "cpp/value_model.hpp"]
    fingerprint = hashlib.sha256()
    for name in dependencies:
        fingerprint.update((ROOT / name).read_bytes())
    generator = directory / "generate-value-data"
    compiler, flags = compiler_options()
    fingerprint.update("\0".join(flags).encode())
    subprocess.run([compiler, *flags, *sources, "-o", str(generator)], cwd=ROOT, check=True)
    return generator, fingerprint.hexdigest()[:16]


def read_shard(path, first_seed, games, pairs=False):
    with path.open("rb") as file:
        header = np.fromfile(file, dtype=np.uint32, count=4)
        if len(header) != 4 or header[0] != 0x42564733 or tuple(header[2:]) != (first_seed, games):
            raise ValueError(f"Unexpected training header: {path}")
        features = int(header[1])
        columns = 1 + 4 * features if pairs else 8 + 2 * features
        data = np.fromfile(file, dtype=np.float32).reshape(-1, columns)
    if (not pairs and (len(data) < games * 50 or data[:, 5].sum() != games)) or not np.isfinite(data).all():
        raise ValueError(f"Incomplete or non-finite training data: {path}")
    return data


def make_data(generator, directory, counts, jobs):
    # The same complete seed range is used irrespective of the number of workers.
    def generate(task):
        split, first, count = task
        path = directory / f"{split}-{first}-{count}.bin"
        pairs = Path(str(path) + ".pairs")
        if not (path.exists() and pairs.exists()):
            with tempfile.TemporaryDirectory(dir=directory) as tmp:
                output = Path(tmp) / "samples.bin"
                subprocess.run([str(generator), str(first), str(count), str(output)], check=True)
                output.replace(path)
                Path(str(output) + ".pairs").replace(pairs)
        return split, read_shard(path, first, count), read_shard(pairs, first, count, pairs=True)

    tasks = [(name, SEEDS[name] + offset, min(128, count - offset))
             for name, count in counts.items() for offset in range(0, count, 128)]
    positions = {name: [] for name in counts}
    comparisons = {name: [] for name in counts}
    with ThreadPoolExecutor(max_workers=jobs) as pool:
        for n, (split, data, pairs) in enumerate(pool.map(generate, tasks), 1):
            positions[split].append(data)
            comparisons[split].append(pairs)
            if n % 8 == 0 or n == len(tasks):
                print(f"Self-play shards {n}/{len(tasks)}", flush=True)
    return ({name: np.concatenate(parts) for name, parts in positions.items()},
            {name: np.concatenate(parts) for name, parts in comparisons.items()})


def tensors(samples):
    phases = torch.from_numpy(samples[:, 0].copy()).long()
    final = torch.from_numpy(samples[:, 1:3].copy())
    handcrafted = torch.from_numpy(samples[:, 6:8].copy())
    features = torch.from_numpy(samples[:, 8:]).reshape(len(samples), 2, -1)
    return phases, final, handcrafted, features


def metrics(final, prediction, phase):
    margin = final[:, 0] - final[:, 1]
    estimate = prediction[:, 0] - prediction[:, 1]
    error = (margin - estimate).abs()
    return {"score_mae": (prediction - final).abs().mean().item(),
            "margin_mae": error.mean().item(),
            "phase1_margin_mae": error[phase == 1].mean().item(),
            "phase1_score_mae": (prediction[phase == 1] - final[phase == 1]).abs().mean().item()}


def float_literal(value):
    text = f"{float(value):.9g}"
    if "." not in text and "e" not in text:
        text += ".0"
    return text + "f"


def export(path, model, mean, deviation, center, scale, feature_count):
    # Fold all affine preprocessing into the weights the native engine evaluates.
    with torch.no_grad():
        selected_weights = model[0].weight / deviation
        hidden_weights = torch.zeros(HIDDEN, feature_count)
        hidden_weights[:, LONG_TERM] = selected_weights
        hidden_bias = model[0].bias - selected_weights @ mean
        output_weights = model[2].weight.flatten() * scale
        output_bias = center + model[2].bias.item() * scale
    lines = ["// Generated by scripts/train-value.py.", "#pragma once", "#include <array>", "",
             "namespace burgundy::value_weights {",
             f"inline constexpr int inputSize = {feature_count};",
             f"inline constexpr int hiddenSize = {HIDDEN};"]
    for name, size, values in [("hiddenWeights", "hiddenSize * inputSize", hidden_weights),
                               ("hiddenBias", "hiddenSize", hidden_bias),
                               ("outputWeights", "hiddenSize", output_weights)]:
        lines.append(f"inline constexpr std::array<float, {size}> {name} = {{")
        vals = values.flatten().tolist()
        for start in range(0, len(vals), 8):
            lines.append("    " + ", ".join(map(float_literal, vals[start:start + 8])) + ",")
        lines.append("};")
    lines += [f"inline constexpr float outputBias = {float_literal(output_bias)};", "}"]
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=path.parent) as tmp:
        temporary = Path(tmp) / path.name
        temporary.write_text("\n".join(lines) + "\n")
        temporary.replace(path)
    return hidden_weights, hidden_bias, output_weights, output_bias


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--train-games", type=int, default=4096)
    parser.add_argument("--validation-games", type=int, default=512)
    parser.add_argument("--test-games", type=int, default=512)
    parser.add_argument("--epochs", type=int, default=45)
    parser.add_argument("--jobs", type=int, default=min(4, os.cpu_count() or 1))
    parser.add_argument("--work-dir", type=Path, default=ROOT / "build/value-training")
    parser.add_argument("--output", type=Path, default=ROOT / "build/value-training/value_weights.hpp")
    parser.add_argument("--report", type=Path, default=ROOT / "build/value-training/report.json")
    args = parser.parse_args()
    counts = {"train": args.train_games, "validation": args.validation_games, "test": args.test_games}
    if not all(0 < count <= 900000 for count in counts.values()) or min(args.epochs, args.jobs) < 1:
        parser.error("Set positive counts and epochs; seed partitions support up to 900000 games per split.")
    directory = args.work_dir.resolve()
    directory.mkdir(parents=True, exist_ok=True)
    generator, data_id = build_generator(directory)
    cache = directory / data_id
    cache.mkdir(exist_ok=True)
    print("Generating complete two-player games with disjoint seed ranges.", flush=True)
    partitions, examples = make_data(generator, cache, counts, args.jobs)
    torch.set_num_threads(min(4, os.cpu_count() or 1))
    torch.manual_seed(MODEL_SEED)
    data = {key: tensors(samples) for key, samples in partitions.items()}
    train_phase, final, handcrafted, x = data["train"]
    feature_count = x.shape[-1]
    remaining = final - handcrafted
    selected = x[:, :, LONG_TERM]
    mean = selected.mean(dim=(0, 1))
    deviation = selected.std(dim=(0, 1)).clamp_min(0.05)
    center, scale = remaining.mean().item(), max(remaining.std().item(), 1.0)
    target = (remaining - center) / scale
    # Keep board assessment in points, with per-seat and differential supervision.
    model = nn.Sequential(nn.Linear(mean.numel(), HIDDEN), nn.ReLU(), nn.Linear(HIDDEN, 1))
    nn.init.zeros_(model[2].weight)
    nn.init.zeros_(model[2].bias)
    optimizer = torch.optim.AdamW(model.parameters(), lr=0.002, weight_decay=0.005)
    train_x = (selected - mean) / deviation
    val_phase, val_final, val_hand, vx = data["validation"]
    val_x = (vx[:, :, LONG_TERM] - mean) / deviation

    # In each pair the first afterstate is preferred by the teacher; within
    # each afterstate seat order is actor, opponent. No hidden future is shared.
    def ranking_tensors(rows):
        gap = torch.from_numpy(rows[:, 0].copy())
        features = torch.from_numpy(rows[:, 1:]).reshape(len(rows), 4, feature_count)
        return gap, (features[:, :, LONG_TERM] - mean) / deviation

    def correction_gap(pair_x):
        r = model(pair_x).squeeze(-1)
        return scale * ((r[:, 0] - r[:, 1]) - (r[:, 2] - r[:, 3]))

    pair_base, pair_x = ranking_tensors(examples["train"])
    val_gap, val_pairs = ranking_tensors(examples["validation"])
    best_epoch, best_loss, best = 0, float("inf"), None
    for epoch in range(1, args.epochs + 1):
        for indices in torch.randperm(len(train_x)).split(1024):
            pred = model(train_x[indices]).squeeze(-1)
            err = pred - target[indices]
            score_loss = err.square().mean() + (err[:, 0] - err[:, 1]).square().mean()
            ids = torch.randint(len(pair_x), (len(indices),))
            correction = correction_gap(pair_x[ids])
            preference_loss = nn.functional.softplus(-(pair_base[ids] + correction) / 2).mean()
            # Limit large local swings when adjacent positions have very
            # similar long-term potential. This stabilizes one-step selection.
            trust_loss = (correction / 4).square().mean()
            loss = score_loss + 0.40 * preference_loss + 0.10 * trust_loss
            optimizer.zero_grad(set_to_none=True)
            loss.backward()
            optimizer.step()
        with torch.no_grad():
            val_pred = val_hand + center + scale * model(val_x).squeeze(-1)
            result = metrics(val_final, val_pred, val_phase)
            preference = nn.functional.softplus(-(val_gap + correction_gap(val_pairs)) / 2).mean().item()
        objective = result["score_mae"] + result["margin_mae"] + 2 * preference
        if objective < best_loss:
            best_loss, best_epoch = objective, epoch
            best = {k: value.detach().clone() for k, value in model.state_dict().items()}
        if epoch == 1 or epoch % 10 == 0:
            print(f"Epoch {epoch}: validation score MAE {result['score_mae']:.2f}, "
                  f"margin MAE {result['margin_mae']:.2f}", flush=True)
        if epoch - best_epoch >= 8:
            break
    model.load_state_dict(best)
    hw, hb, ow, ob = export(args.output, model, mean, deviation, center, scale, feature_count)
    report = {
        "architecture": f"shared seat MLP, {mean.numel()}/{feature_count} inputs -> {HIDDEN} ReLU -> point correction",
        "objective": "handcrafted points + learned residual; final scores, margins and same-position action preferences",
        "teacher": "standard tactical, with seeded exploratory and fixed 8-simulation heuristic ISMCTS variants",
        "seeds": SEEDS, "games": counts, "positions": {k: len(v) for k, v in partitions.items()},
        "teacher_scores": {}, "preference_pairs": {k: len(v) for k, v in examples.items()},
        "weight_seed": MODEL_SEED, "data_id": data_id,
        "epochs": args.epochs, "best_epoch": best_epoch,
        "weights_sha256": hashlib.sha256(args.output.read_bytes()).hexdigest(),
        "metrics": {},
    }
    for name, samples in partitions.items():
        scores = samples[samples[:, 5] == 1, 1:3]
        report["teacher_scores"][name] = {"mean": float(scores.mean()), "maximum": int(scores.max()),
                                          "share_over_200": float((scores > 200).mean())}
    with torch.no_grad():
        for name in ["validation", "test"]:
            p, f, b, raw = data[name]
            native = b + (torch.relu(raw @ hw.T + hb) @ ow + ob)
            reference = b + center + scale * model((raw[:, :, LONG_TERM] - mean) / deviation).squeeze(-1)
            drift = (native - reference).abs().max().item()
            if drift >= 0.005:
                raise RuntimeError(f"Folded network differs from training network by {drift} points")
            old_gap, pairs = ranking_tensors(examples[name])
            residual_lead = (native[:, 0] - native[:, 1]) - (b[:, 0] - b[:, 1])
            def agreement(gap):
                return ((gap > 1e-4).float() + .5 * (gap.abs() <= 1e-4).float()).mean().item()
            report["metrics"][name] = {
                "model": metrics(f, native, p),
                "handcrafted": metrics(f, b, p),
                "teacher_pair_agreement": {"model": agreement(old_gap + correction_gap(pairs)),
                                           "handcrafted": agreement(old_gap)},
                "absolute_margin_correction_points_p50_p95_max": [
                    float(torch.quantile(residual_lead.abs(), q)) for q in (0.5, 0.95, 1.0)],
                "export_max_error_points": drift,
            }
    args.report.parent.mkdir(parents=True, exist_ok=True)
    args.report.write_text(json.dumps(report, indent=2) + "\n")
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
