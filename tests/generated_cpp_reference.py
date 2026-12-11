"""Records or compares the C++ the compiler generates, byte for byte.

Jobs are every codegen command in the build's build.ninja (so each test's flags are
kept) plus every .cactus file under examples/ and tests/fixtures/ with default flags.
Files that are not valid roots record their diagnostics and exit code instead.

  record:  python generated_cpp_reference.py record  <reference-dir> --cactus <exe> --build-dir <dir>
  compare: python generated_cpp_reference.py compare <reference-dir> --cactus <exe> --build-dir <dir>
  --only/--skip take a regex over output names, for a quick check of a few programs.
"""

import argparse
import concurrent.futures
import filecmp
import os
import re
import shutil
import subprocess
import sys
import tempfile
from collections import defaultdict
from pathlib import Path

SOURCE_DIR = Path(__file__).resolve().parent.parent
COMMAND_RE = re.compile(r'cactus\.exe (\S+\.cactus) (.*?)"?$')


def ninja_jobs(build_dir: Path):
    jobs = {}
    ninja = build_dir / "build.ninja"
    for line in ninja.read_text(encoding="utf-8", errors="replace").splitlines():
        line = line.strip()
        if not line.startswith("COMMAND = ") or "--backend" not in line or "cactus.exe" not in line:
            continue
        command = line.split(" && ")[-1].rstrip('"')
        match = COMMAND_RE.search(command)
        if match is None:
            continue
        tokens = match.group(2).split()
        flags, output = [], None
        index = 0
        while index < len(tokens):
            token = tokens[index]
            if token in ("--output", "-o"):
                output = tokens[index + 1]
                index += 2
                continue
            if token == "--backend":
                index += 2
                continue
            flags.append(token)
            index += 1
        if output is None:
            continue
        jobs[Path(output).name] = (Path(match.group(1)), flags)
    return jobs


def source_jobs(built):
    """Every .cactus file the build does not already compile with default flags. In an
    example directory the build compiles an entry of, the other files are its modules."""
    built_plain = {str(source).lower() for source, flags in built.values() if not flags}
    entry_dirs = {str(source.parent).lower() for source, _ in built.values()}
    jobs = {}
    for root in ("examples", "tests/fixtures"):
        for path in sorted((SOURCE_DIR / root).rglob("*.cactus")):
            relative = path.relative_to(SOURCE_DIR)
            if "build" in relative.parts or str(path).lower() in built_plain:
                continue
            if relative.parts[0] == "examples" and len(relative.parts) > 2 and str(path.parent).lower() in entry_dirs:
                continue
            name = "__".join(relative.parts) + ".default.cpp"
            jobs[name] = (path, [])
    return jobs


def all_jobs(build_dir: Path, only, skip):
    built = {}
    seen = set()
    # Two targets built from the same source with the same flags print the same code.
    for name, (source, flags) in sorted(ninja_jobs(build_dir).items()):
        key = (str(source).lower(), tuple(flags))
        if key not in seen:
            seen.add(key)
            built[name] = (source, flags)
    jobs = source_jobs(built)
    jobs.update(built)
    return {
        name: job
        for name, job in jobs.items()
        if (only is None or re.search(only, name)) and (skip is None or not re.search(skip, name))
    }


def run_job(cactus: Path, out_dir: Path, name: str, source: Path, flags):
    output = out_dir / name
    result = subprocess.run(
        [str(cactus), str(source), "--backend", "cpp-entt", "--output", str(output), *flags],
        cwd=SOURCE_DIR,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
    )
    log = [line for line in result.stderr.splitlines() if not line.startswith("Generated ")]
    (out_dir / (name + ".log")).write_text(
        f"exit {result.returncode}\n" + "\n".join(log) + "\n", encoding="utf-8", newline="\n"
    )


def generate(cactus: Path, jobs, out_dir: Path, jobs_count: int):
    # Programs in one directory share its module cache, so they run one after another.
    groups = defaultdict(list)
    for name, (source, flags) in jobs.items():
        groups[str(source.parent).lower()].append((name, source, flags))

    def run_group(group):
        for name, source, flags in group:
            run_job(cactus, out_dir, name, source, flags)

    with concurrent.futures.ThreadPoolExecutor(max_workers=jobs_count) as pool:
        list(pool.map(run_group, groups.values()))
    return len(jobs)


def first_difference(left: Path, right: Path):
    a = left.read_bytes().splitlines()
    b = right.read_bytes().splitlines()
    for number, (x, y) in enumerate(zip(a, b), start=1):
        if x != y:
            return f"line {number}:\n  - {x.decode(errors='replace')}\n  + {y.decode(errors='replace')}"
    return f"line {min(len(a), len(b)) + 1}: lengths {len(a)} and {len(b)} lines"


def compare(reference: Path, actual: Path, names):
    expected = {p.name for p in reference.iterdir() if p.name in names}
    produced = {p.name for p in actual.iterdir()}
    problems = []
    for name in sorted(expected - produced):
        problems.append(f"missing: {name}")
    for name in sorted(produced - expected):
        problems.append(f"new: {name}")
    for name in sorted(expected & produced):
        if not filecmp.cmp(reference / name, actual / name, shallow=False):
            problems.append(f"differs: {name} at {first_difference(reference / name, actual / name)}")
    return problems


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("mode", choices=("record", "compare"))
    parser.add_argument("reference", type=Path)
    parser.add_argument("--cactus", type=Path, required=True)
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--jobs", type=int, default=max(1, (os.cpu_count() or 2) // 2))
    parser.add_argument("--only", help="regex: compile only the programs whose output name matches")
    parser.add_argument("--skip", help="regex: skip the programs whose output name matches")
    args = parser.parse_args()
    jobs = all_jobs(args.build_dir, args.only, args.skip)
    names = set(jobs) | {name + ".log" for name in jobs}

    if args.mode == "record":
        shutil.rmtree(args.reference, ignore_errors=True)
        args.reference.mkdir(parents=True)
        count = generate(args.cactus, jobs, args.reference, args.jobs)
        print(f"recorded {count} programs in {args.reference}")
        return 0

    with tempfile.TemporaryDirectory() as temp:
        actual = Path(temp)
        count = generate(args.cactus, jobs, actual, args.jobs)
        problems = compare(args.reference, actual, names)
    for problem in problems:
        print(problem)
    print(f"compared {count} programs: {len(problems)} differences")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
