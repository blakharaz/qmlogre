#!/usr/bin/env python3
"""Run the mandatory clang-tidy correctness gate (issue #102).

The gate is deliberately narrow and deterministic:

* Only first-party component (`ogreqml/`) and demo (`demo/`) translation units
  from a Clang compilation database are checked. Tests, generated Qt sources,
  build trees and the vendored `ogreqml/src/vulkan-shim/` are excluded.
* The database must have been produced by Clang; a gcc-generated database is
  rejected instead of silently checking with mismatched flags.
* Diagnostics are reported only when they point at first-party component/demo
  sources or headers. Clang's analyzer can report findings inside third-party
  system headers even with `--header-filter` (measured with Clang 23.1.7 on
  OgreVector.h), so the output is filtered by path as well.
* The selected checks are in `.clang-tidy`; this driver upgrades every enabled
  diagnostic to an error and fails on any first-party warning/error.

Usage:
    scripts/check-clang-tidy.py --build-dir build-tidy [--jobs N]
    CLANG_TIDY=/path/to/clang-tidy scripts/check-clang-tidy.py ...
"""

import argparse
import json
import os
import re
import shlex
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

FIRST_PARTY_ROOTS = ("ogreqml/", "demo/")
VENDORED_PREFIXES = ("ogreqml/src/vulkan-shim/",)
SOURCE_SUFFIXES = {".cpp", ".cc", ".cxx"}
DIAGNOSTIC_RE = re.compile(
    r"^(?P<path>.+):(?P<line>\d+):(?P<column>\d+): (?P<severity>warning|error|note): (?P<message>.*)$"
)
# clang-tidy 23 prints one of these per matching compile command even with
# --quiet; they are progress noise, not diagnostics.
PROGRESS_RE = re.compile(r"^\[\d+/\d+\](?: \(\d+/\d+\))? Processing file ")


class DriverError(Exception):
    pass


def normalize_repo_path(path, repo_root):
    """Resolve a path from the database or clang-tidy output against the repo."""
    path = Path(path)
    if not path.is_absolute():
        path = repo_root / path
    return os.path.normpath(os.path.abspath(str(path)))


def relative_to_repo(path, repo_root):
    return os.path.relpath(path, repo_root).replace(os.sep, "/")


def is_first_party_file(path, repo_root):
    rel = relative_to_repo(path, repo_root)
    if rel.startswith("../") or rel == "..":
        return False
    if not any(rel.startswith(root) for root in FIRST_PARTY_ROOTS):
        return False
    return not any(rel.startswith(prefix) for prefix in VENDORED_PREFIXES)


def compiler_from_entry(entry):
    if "arguments" in entry:
        tokens = list(entry["arguments"])
    elif "command" in entry:
        tokens = shlex.split(entry["command"])
    else:
        raise DriverError(f"compile_commands entry has no command/arguments: {entry.get('file', '<unknown>')}")
    if not tokens:
        raise DriverError(f"empty compile command for {entry.get('file', '<unknown>')}")
    index = 0
    # Tolerate a compiler launcher in front of clang (e.g. ccache clang++ ...).
    while index < len(tokens) and os.path.basename(tokens[index]) in ("ccache", "sccache"):
        index += 1
    if index >= len(tokens):
        raise DriverError(f"missing compiler command for {entry.get('file', '<unknown>')}")
    return tokens[index]


def select_entries(build_dir, repo_root):
    database = build_dir / "compile_commands.json"
    if not database.is_file():
        raise DriverError(
            f"missing {database}; configure with -DCMAKE_EXPORT_COMPILE_COMMANDS=ON using clang++"
        )
    with database.open(encoding="utf-8") as handle:
        entries = json.load(handle)
    if not isinstance(entries, list):
        raise DriverError(f"{database} is not a compilation database list")

    selected_by_path = {}
    for entry in entries:
        file_name = entry.get("file")
        if not file_name:
            continue
        if not Path(file_name).is_absolute():
            file_name = Path(entry.get("directory", build_dir)) / file_name
        path = normalize_repo_path(file_name, repo_root)
        if Path(path).suffix not in SOURCE_SUFFIXES:
            continue
        if not is_first_party_file(path, repo_root):
            continue
        compiler = compiler_from_entry(entry)
        compiler_name = os.path.basename(compiler)
        if not compiler_name.startswith("clang"):
            raise DriverError(
                f"non-Clang compilation database entry for {relative_to_repo(path, repo_root)}: "
                f"{compiler_name}; configure with -DCMAKE_CXX_COMPILER=clang++ "
                "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON"
            )
        # A source can be compiled into several targets (the demo TUs are also
        # linked into tests); clang-tidy checks the file itself, so once is enough.
        selected_by_path.setdefault(path, compiler)

    selected = sorted(selected_by_path.items(), key=lambda item: item[0])
    if not selected:
        raise DriverError(
            f"no first-party component/demo translation units found in {database} "
            f"(repo root {repo_root})"
        )
    return selected


def filter_output(output, repo_root):
    """Keep diagnostic blocks in first-party files; drop third-party headers.

    Anything that is not a progress line or a diagnostic block is collected as
    a tool error, so unexpected clang-tidy output fails closed instead of being
    silently printed and ignored.

    Returns (filtered_text, diagnostic_count, dropped_count, tool_errors).
    """
    kept_blocks = []
    current_lines = []
    current_keep = False
    current_is_diagnostic = False
    tool_errors = []
    kept_diagnostics = 0
    dropped_diagnostics = 0

    def flush():
        nonlocal kept_diagnostics, dropped_diagnostics
        if not current_lines:
            return
        if current_keep:
            kept_blocks.append("\n".join(current_lines))
            if current_is_diagnostic:
                kept_diagnostics += 1
        elif current_is_diagnostic:
            dropped_diagnostics += 1

    for raw in output.splitlines():
        if PROGRESS_RE.match(raw):
            continue
        if "Error while processing" in raw or raw.startswith("clang-tidy: error:"):
            tool_errors.append(raw)
            continue
        match = DIAGNOSTIC_RE.match(raw)
        if match and match.group("severity") in ("warning", "error"):
            flush()
            path = normalize_repo_path(match.group("path"), repo_root)
            current_lines = [raw]
            current_keep = is_first_party_file(path, repo_root)
            current_is_diagnostic = True
        elif match and match.group("severity") == "note":
            if current_lines:
                current_lines.append(raw)
            else:
                tool_errors.append(raw)
        elif current_lines:
            current_lines.append(raw)
        elif raw.strip():
            tool_errors.append(raw)
    flush()

    filtered = "\n".join(kept_blocks)
    return filtered, kept_diagnostics, dropped_diagnostics, tool_errors


def run_one_file(clang_tidy, config_file, build_dir, source, repo_root):
    command = [
        clang_tidy,
        "-p",
        str(build_dir),
        "--config-file",
        str(config_file),
        "--warnings-as-errors=*",
        "--quiet",
        source,
    ]
    process = subprocess.run(
        command,
        cwd=repo_root,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        check=False,
    )
    filtered, kept, dropped, tool_errors = filter_output(process.stdout, repo_root)
    return process.returncode, filtered, kept, dropped, tool_errors


def main(argv=None):
    parser = argparse.ArgumentParser(description="Run the mandatory clang-tidy correctness gate")
    parser.add_argument("--build-dir", default="build", help="CMake build directory with compile_commands.json")
    parser.add_argument("--repo-root", default=str(Path(__file__).resolve().parent.parent))
    parser.add_argument("--clang-tidy", default=os.environ.get("CLANG_TIDY") or shutil.which("clang-tidy") or "clang-tidy")
    parser.add_argument("--jobs", type=int, default=min(4, os.cpu_count() or 1))
    parser.add_argument("--list-files", action="store_true", help="print selected translation units and exit")
    args = parser.parse_args(argv)

    repo_root = Path(args.repo_root).resolve()
    build_dir = Path(args.build_dir).resolve()
    if not repo_root.is_dir():
        print(f"error: repo root does not exist: {repo_root}", file=sys.stderr)
        return 2
    if args.jobs < 1:
        print("error: --jobs must be >= 1", file=sys.stderr)
        return 2

    try:
        selected = select_entries(build_dir, repo_root)
    except DriverError as error:
        print(f"error: {error}", file=sys.stderr)
        return 2

    if args.list_files:
        for source, _ in selected:
            print(relative_to_repo(source, repo_root))
        return 0

    config_file = repo_root / ".clang-tidy"
    if not config_file.is_file():
        print(f"error: missing {config_file}", file=sys.stderr)
        return 2
    if shutil.which(args.clang_tidy) is None and not Path(args.clang_tidy).is_file():
        print(f"error: clang-tidy executable not found: {args.clang_tidy}", file=sys.stderr)
        return 2

    results = []
    with ThreadPoolExecutor(max_workers=args.jobs) as pool:
        futures = [
            pool.submit(run_one_file, args.clang_tidy, config_file, build_dir, source, repo_root)
            for source, _ in selected
        ]
        for (source, _), future in zip(selected, futures):
            try:
                code, filtered, kept, dropped, tool_errors = future.result()
            except Exception as error:  # pragma: no cover - defensive harness error
                results.append((source, 2, "", 0, 0, [str(error)]))
                continue
            results.append((source, code, filtered, kept, dropped, tool_errors))

    failed = False
    total_diagnostics = 0
    for source, code, filtered, kept, dropped, tool_errors in results:
        rel = relative_to_repo(source, repo_root)
        if filtered:
            print(filtered)
        if tool_errors:
            failed = True
            for line in tool_errors:
                print(f"{rel}: {line}", file=sys.stderr)
        if kept:
            failed = True
            total_diagnostics += kept
        elif code not in (0, 1):
            failed = True
            print(f"error: clang-tidy exited {code} while checking {rel}", file=sys.stderr)
        elif code == 1 and dropped == 0:
            failed = True
            print(
                f"error: clang-tidy exited 1 while checking {rel} without a first-party diagnostic",
                file=sys.stderr,
            )

    if failed:
        print(
            f"clang-tidy: {total_diagnostics} first-party diagnostic(s) in "
            f"{len(selected)} translation unit(s)",
            file=sys.stderr,
        )
        return 1
    print(f"clang-tidy: {len(selected)} translation unit(s) clean")
    return 0


if __name__ == "__main__":
    sys.exit(main())
