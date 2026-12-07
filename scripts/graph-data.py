"""Collect one complete 100 ms teacher game per file, atomically."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import gzip
import json
from pathlib import Path
import subprocess
import tempfile


def collect(args, seed):
    dest = args.out / f"{seed}.jsonl.gz"
    if dest.exists():
        return
    raw = subprocess.check_output([str(args.engine.resolve()), str(seed), "-1", "100"])
    if "scores" not in json.loads(raw.splitlines()[-1]):
        raise ValueError("incomplete game")
    with tempfile.NamedTemporaryFile(dir=args.out, delete=False) as f:
        f.write(gzip.compress(raw, compresslevel=1, mtime=0))
    Path(f.name).replace(dest)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("engine", type=Path)
    p.add_argument("out", type=Path)
    p.add_argument("--games", type=int, default=152)
    p.add_argument("--seed", type=int, default=15101000)
    p.add_argument("--jobs", type=int, default=16)
    args = p.parse_args()
    args.out.mkdir(exist_ok=True, parents=True)
    with ThreadPoolExecutor(args.jobs) as pool:
        list(pool.map(lambda seed: collect(args, seed), range(args.seed, args.seed+args.games)))
