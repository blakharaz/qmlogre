#!/usr/bin/env python3
"""Diff-aware local parity gate for the SonarCloud rule classes (issue #101).

PR #113's first Sonar round reported 17 new issues in seven rule classes. This
script reproduces locally the ones that an *existing* clang-tidy check already
covers, scoped to the lines a pull request would change, so the findings
surface before the CI scan does. No new check logic is written here: the gate
is a diff-aware wrapper around the built-in checks below.

Existing clang-tidy checks used (parity with Sonar rule classes):

* cpp:S3230 (member assignment in a constructor)
  -> cppcoreguidelines-prefer-member-initializer
* cpp:S3630 (reinterpret_cast)
  -> cppcoreguidelines-pro-type-reinterpret-cast
* cpp:S3776 (cognitive complexity above 25)
  -> readability-function-cognitive-complexity with Threshold 25

Rule classes with no existing clang-tidy check are deliberately NOT covered and
stay a CI/Sonar responsibility: cpp:S3608 (implicit default lambda captures),
cpp:S1188 (lambdas longer than 20 lines), cpp:S6004 (use an if-init statement)
and cpp:S3624 (destructor/resource management).

Scope and contract:

* The changed lines come from `git diff --unified=0 <merge-base> <base-ref>`,
  i.e. everything tracked by git relative to the merge of the base branch
  (committed, staged and unstaged; untracked files are invisible to git and
  therefore also to this gate).
* Only first-party component/demo/test C++ sources and headers
  (ogreqml/, demo/, tests/, vendored shims excluded) are checked. Diagnostics
  are kept only when their path-resolved file and line fall inside a changed
  range, mirroring Sonar's new-code definition; a complexity regression inside
  a function whose changed lines do not include the diagnostic line is not
  reported. The filtering happens in this script on normpath-resolved paths,
  not via clang-tidy's --line-filter, which matches paths lexically and
  silently drops diagnostics from database include paths containing '..'
  segments (measured: CMake emits -I<repo>/tests/../ogreqml/src).
* The clang-tidy pass needs a Clang compilation database (the same
  -DCMAKE_EXPORT_COMPILE_COMMANDS=ON clang++ configure as the mandatory gate).
  A changed source without a database entry, or a changed header no database
  TU includes, is reported as a warning and skips the clang-tidy pass for that
  file.

Usage:
    scripts/check-sonar-parity.py --build-dir build-tidy [--base origin/main]
                                  [--jobs N] [--repo-root DIR]
    CLANG_TIDY=/path/to/clang-tidy scripts/check-sonar-parity.py ...
"""

import argparse
import importlib.util
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

# Reuse the mandatory gate driver's compilation-database selection helpers and
# fail-closed output filter; its first-party scope is widened to tests/ for the
# parity pass via set_first_party_roots().
_DRIVER_PATH = Path(__file__).resolve().parent / "check-clang-tidy.py"
_spec = importlib.util.spec_from_file_location("check_clang_tidy_driver", _DRIVER_PATH)
_driver = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(_driver)

PARITY_ROOTS = ("ogreqml/", "demo/", "tests/")
VENDORED_PREFIX = "ogreqml/src/vulkan-shim/"
SOURCE_SUFFIXES = {".cpp", ".cc", ".cxx"}
HEADER_SUFFIXES = {".h", ".hpp"}
CPP_SUFFIXES = SOURCE_SUFFIXES | HEADER_SUFFIXES

COGNITIVE_COMPLEXITY_THRESHOLD = 25  # Sonar cpp:S3776 allows up to 25

# Existing built-in clang-tidy checks mirroring the Sonar rule classes; each
# entry is paired with the Sonar rule it stands in for (docstring above).
PARITY_CHECKS = (
    "cppcoreguidelines-prefer-member-initializer",
    "cppcoreguidelines-pro-type-reinterpret-cast",
    "readability-function-cognitive-complexity",
)

COVERAGE_NOTE = (
    "sonar-parity: covered cpp:S3230/S3630/S3776 via existing clang-tidy checks; "
    "not covered: cpp:S3608, cpp:S1188, cpp:S6004, cpp:S3624 (no clang-tidy equivalent)"
)

HUNK_RE = re.compile(r"^@@ -\d+(?:,\d+)? \+(\d+)(?:,(\d+))? @@")
INCLUDE_RE = re.compile(r'#include\s*"([^"\n]+)"')
# Git's C-style path quoting escapes (quote.c): \a \b \f \n \r \t \v \" \\,
# plus octal \NNN for raw bytes (non-ASCII / other control bytes).
_GIT_C_ESCAPES = {
    "a": b"\a",
    "b": b"\b",
    "f": b"\f",
    "n": b"\n",
    "r": b"\r",
    "t": b"\t",
    "v": b"\v",
    "\\": b"\\",
    '"': b'"',
}
# --base whitelist (pythonsecurity:S8705, CWE-88): a value git could parse as
# an option - a leading '-' is the injection shape - or carrying shell/path
# metacharacters is rejected before any subprocess call sees it. Ref-shaped
# names only: origin/main, main, HEAD, v1.2.3, feature/x, full commit SHAs.
SAFE_BASE_REF = re.compile(r"[A-Za-z0-9][A-Za-z0-9._/-]*")


class ParityError(Exception):
    pass


# -- diff scope ---------------------------------------------------------------


def _unquote_git_path(path):
    """Undo git's C-style quoting of paths with special characters.

    The escapes are assembled into bytes first and then decoded with the
    filesystem encoding: git writes non-ASCII bytes as octal escapes
    (`Caf\\303\\251.cpp` for UTF-8 "Café.cpp"), so chr() per byte would
    mojibake the path and miss the compile-database entry (CodeRabbit finding
    on PR #113).
    """
    if not (len(path) >= 2 and path.startswith('"') and path.endswith('"')):
        return path
    body = path[1:-1]
    decoded = bytearray()
    index = 0
    while index < len(body):
        char = body[index]
        if char != "\\" or index + 1 >= len(body):
            decoded += os.fsencode(char)
            index += 1
            continue
        next_char = body[index + 1]
        if next_char in "01234567":
            end = index + 1
            while end < len(body) and end < index + 4 and body[end] in "01234567":
                end += 1
            decoded.append(int(body[index + 1 : end], 8))
            index = end
            continue
        decoded += _GIT_C_ESCAPES.get(next_char, os.fsencode(next_char))
        index += 2
    return os.fsdecode(bytes(decoded))


def _new_side_path(raw):
    """The new-side path of a '+++ ' diff line, or None for a deleted file."""
    path = _unquote_git_path(raw[4:].strip())
    if path == "/dev/null":
        return None
    return path[2:] if path.startswith("b/") else path


def _hunk_new_lines(raw):
    """(start, count) of a '@@ ... @@' line, or None when it adds no lines."""
    match = HUNK_RE.match(raw)
    if match is None:
        return None
    start = int(match.group(1))
    count = int(match.group(2)) if match.group(2) is not None else 1
    return (start, count) if count > 0 else None


def parse_diff_ranges(diff_text):
    """Map repo-relative paths to their new-side changed line ranges.

    Ranges are 1-based inclusive (start, end) pairs, one per hunk with at
    least one added line; deletions and deleted files contribute nothing.
    A `+++ ` line is a new-side file header only before the first hunk of
    the current file: inside hunk content it is an added line such as
    `++ counter;` and must not replace `current` (CodeRabbit finding).
    """
    ranges = {}
    current = None
    in_hunks = False
    for raw in diff_text.splitlines():
        if raw.startswith("diff --git "):
            current = None
            in_hunks = False
            continue
        if raw.startswith("+++ ") and not in_hunks:
            current = _new_side_path(raw)
            if current is not None:
                ranges.setdefault(current, [])
            continue
        if not raw.startswith("@@"):
            continue
        in_hunks = True
        if current is None:
            continue
        hunk = _hunk_new_lines(raw)
        if hunk is None:
            continue
        start, count = hunk
        ranges[current].append((start, start + count - 1))
    return {path: hunks for path, hunks in ranges.items() if hunks}


def is_parity_path(rel):
    if not rel.startswith(PARITY_ROOTS):
        return False
    return not rel.startswith(VENDORED_PREFIX)


def merge_ranges(ranges):
    merged = []
    for start, end in sorted(ranges):
        if merged and start <= merged[-1][1] + 1:
            merged[-1] = (merged[-1][0], max(merged[-1][1], end))
        else:
            merged.append((start, end))
    return merged


def build_line_gate(changed, repo_root):
    """A line_gate callable keeping only diagnostics on changed lines.

    Paths are matched after the driver's normpath resolution, so database
    include paths with '..' segments (measured: CMake emits
    -I<repo>/tests/../ogreqml/src for the test targets, and clang-tidy 23.1.7
    echoes the synthesized header path verbatim) still match the
    repository-relative changed file. clang-tidy's own --line-filter matches
    lexically and silently drops such diagnostics, which is why the parity
    pass filters here instead of passing --line-filter.
    """
    ranges_by_path = {
        _driver.normalize_repo_path(repo_root / rel, repo_root): merge_ranges(ranges)
        for rel, ranges in changed.items()
    }

    def line_gate(path, line):
        ranges = ranges_by_path.get(path)
        return ranges is not None and any(start <= line <= end for start, end in ranges)

    return line_gate


# -- clang-tidy parity pass ----------------------------------------------------


def generate_tidy_config():
    """The generated .clang-tidy for the parity pass (YAML text).

    Only existing built-in checks are selected; no custom check logic is
    written here.
    """
    lines = ["Checks: >", "  -*,"]
    lines.extend(
        f"  {check}{',' if index < len(PARITY_CHECKS) - 1 else ''}"
        for index, check in enumerate(PARITY_CHECKS)
    )
    lines.extend(
        [
            "CheckOptions:",
            "  - key: readability-function-cognitive-complexity.Threshold",
            f"    value: {COGNITIVE_COMPLEXITY_THRESHOLD}",
            "HeaderFilterRegex: '(^|/)(ogreqml|demo|tests)/'",
            "ExcludeHeaderFilterRegex: '(^|/)vulkan-shim/'",
            "WarningsAsErrors: ''",
        ]
    )
    return "\n".join(lines) + "\n"


def collect_entries(build_dir, repo_root):
    """First-party sources (component, demo, tests) from a Clang database."""
    _driver.set_first_party_roots(PARITY_ROOTS)
    database = build_dir / "compile_commands.json"
    if not database.is_file():
        raise ParityError(
            f"missing {database}; configure with -DCMAKE_EXPORT_COMPILE_COMMANDS=ON using clang++"
        )
    with database.open(encoding="utf-8") as handle:
        entries = json.load(handle)
    if not isinstance(entries, list):
        raise ParityError(f"{database} is not a compilation database list")

    selected_by_path = {}
    for entry in entries:
        file_name = entry.get("file")
        if not file_name:
            continue
        directory = _driver.entry_compile_directory(entry, build_dir, repo_root)
        if not Path(file_name).is_absolute():
            file_name = directory / file_name
        path = _driver.normalize_repo_path(file_name, repo_root)
        if Path(path).suffix not in SOURCE_SUFFIXES:
            continue
        if not _driver.is_first_party_file(path, repo_root):
            continue
        compiler = _driver.compiler_from_entry(entry)
        if not os.path.basename(compiler).startswith("clang"):
            raise ParityError(
                f"non-Clang compilation database entry for "
                f"{_driver.relative_to_repo(path, repo_root)}: {os.path.basename(compiler)}; "
                "configure with -DCMAKE_CXX_COMPILER=clang++ "
                "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON"
            )
        _driver.record_selected(selected_by_path, path, compiler, directory)
    return sorted(selected_by_path.items(), key=lambda item: item[0])


def _header_index(repo_root):
    """First-party header paths by basename, for transitive include lookup."""
    index = {}
    for root in PARITY_ROOTS:
        directory = repo_root / root
        if not directory.is_dir():
            continue
        for path in directory.rglob("*"):
            if path.suffix not in HEADER_SUFFIXES:
                continue
            normalized = _driver.normalize_repo_path(path, repo_root)
            if _driver.is_first_party_file(normalized, repo_root):
                index.setdefault(path.name, set()).add(normalized)
    return index


def _quoted_include_names(path):
    """Basenames of the quoted includes written directly in a file."""
    try:
        text = Path(path).read_text(encoding="utf-8", errors="replace")
    except OSError:
        return ()
    return [
        Path(match.group(1).replace("\\", "/")).name
        for match in INCLUDE_RE.finditer(text)
    ]


def _transitive_include_names(source, header_index):
    """Quoted-include basenames reachable from a source, including wrappers."""
    names = set()
    seen = {source}
    pending = [source]
    while pending:
        for name in _quoted_include_names(pending.pop()):
            names.add(name)
            for header in header_index.get(name, ()):
                if header not in seen:
                    seen.add(header)
                    pending.append(header)
    return names


def map_headers_to_tus(selected, repo_root):
    """Map quoted-include basenames to the database sources that include them.

    Includes are followed transitively: a changed header reached only through
    wrapper headers still maps to every source that reaches it. The repo
    includes internal headers by basename only (measured: every `#include
    "..."` in ogreqml/, demo/ and tests/), so the basename is the mapping key;
    an ambiguous basename maps to every matching header and includer, which
    only costs extra clang-tidy invocations, never misses a TU.
    """
    header_index = _header_index(repo_root)
    by_basename = {}
    for source, _ in selected:
        for name in _transitive_include_names(source, header_index):
            by_basename.setdefault(name, set()).add(source)
    return by_basename


def run_one_file(clang_tidy, config_file, build_dir, source, compile_dirs, repo_root, line_gate):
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
    filtered, kept, dropped, tool_errors = _driver.filter_output(
        process.stdout, repo_root, compile_dirs, line_gate=line_gate
    )
    return process.returncode, filtered, kept, dropped, tool_errors


# -- driver ---------------------------------------------------------------------


def make_parser():
    parser = argparse.ArgumentParser(
        description="Run the diff-aware Sonar-parity gate (issue #101) on changed lines"
    )
    parser.add_argument("--build-dir", default="build", help="CMake build directory with compile_commands.json")
    parser.add_argument("--repo-root", default=str(Path(__file__).resolve().parent.parent))
    parser.add_argument(
        "--clang-tidy",
        default=os.environ.get("CLANG_TIDY") or shutil.which("clang-tidy") or "clang-tidy",
    )
    parser.add_argument("--jobs", type=int, default=min(4, os.cpu_count() or 1))
    parser.add_argument("--base", default="origin/main", help="base branch/ref to diff against")
    return parser


def git(repo_root, *args):
    return subprocess.run(["git", *args], cwd=repo_root, capture_output=True, text=True, check=False)


def sanitize_base_ref(ref):
    """The --base value as a fresh, argv-safe ref name, or ValueError.

    The value handed to git/subprocess is this return value, never the
    original argparse string: ``matched.group(0)`` is a fresh string
    constrained by SAFE_BASE_REF - an alphanumeric first character excludes
    every option-injection shape, since a git option starts with '-'. This
    return-value shape is what the S8705 taint analysis needs (measured on
    head 44ecfbe: validating the original value in place - void validator,
    error string, early return - still flagged the flow at the git() sink;
    the same dead end is recorded by ForgeAI-Toolkit's gate_git_ref.py).
    """
    matched = SAFE_BASE_REF.fullmatch(ref or "")
    if matched is None:
        raise ValueError(
            f"--base {ref!r} is not a ref name (expected [A-Za-z0-9][A-Za-z0-9._/-]*)"
        )
    return matched.group(0)


def validate_args(args, repo_root):
    """CLI sanity in the driver's validate_args shape: error message or None."""
    if not repo_root.is_dir():
        return f"repo root does not exist: {repo_root}"
    if args.jobs < 1:
        return "--jobs must be >= 1"
    return None


def validate_tool(clang_tidy):
    if shutil.which(clang_tidy) is None and not Path(clang_tidy).is_file():
        return f"clang-tidy executable not found: {clang_tidy}"
    return None


def changed_ranges(repo_root, base):
    """(changed new-side line ranges, error) from merge-base(base, HEAD) to the worktree."""
    merge_base = git(repo_root, "merge-base", base, "HEAD")
    if merge_base.returncode != 0:
        return None, f"cannot merge-base '{base}' against HEAD: {merge_base.stderr.strip()}"
    # Explicit prefixes and inter-hunk context: diff.mnemonicPrefix /
    # diff.noprefix would rewrite the `+++ ` header paths (measured:
    # mnemonicPrefix emits `+++ w/<path>`, which is_parity_path rejects), and
    # diff.interHunkContext merges hunks despite --unified=0 (measured:
    # changed lines 1 and 5 become one `+1,5` hunk with interHunkContext=4,
    # marking unchanged line 3 as changed).
    diff = git(
        repo_root,
        "diff",
        "--unified=0",
        "--inter-hunk-context=0",
        "--no-color",
        "--no-ext-diff",
        "--no-textconv",
        "--src-prefix=a/",
        "--dst-prefix=b/",
        merge_base.stdout.strip(),
    )
    if diff.returncode != 0:
        return None, f"git diff failed: {diff.stderr.strip()}"
    return parse_diff_ranges(diff.stdout), None


def _source_entries(rel, path, selected_by_path, warnings):
    """(tu, compile-dir) entries for a changed source; warns when the DB lacks it."""
    if path not in selected_by_path:
        warnings.append(
            f"{rel}: changed but absent from the compile database; clang-tidy pass skipped"
        )
        return []
    return [(path, selected_by_path[path][1])]


def _header_entries(rel, header_map, selected_by_path, warnings):
    """(tu, compile-dir) entries for a changed header; warns when no TU includes it."""
    includers = header_map.get(Path(rel).name, ())
    if not includers:
        warnings.append(
            f"{rel}: changed but no compile-database translation unit includes it; "
            "clang-tidy pass skipped"
        )
        return []
    return [(tu, selected_by_path[tu][1]) for tu in includers]


def collect_tu_dirs(parity_changed, selected_by_path, header_map, repo_root):
    """(tu_dirs, warnings): changed files mapped to the TUs that compile them."""
    tu_dirs = {}
    warnings = []
    for rel in sorted(parity_changed):
        # The database keys are normalized absolute strings (normalize_repo_path);
        # a pathlib PurePath would never match them as a dict key.
        path = _driver.normalize_repo_path(repo_root / rel, repo_root)
        if Path(rel).suffix in SOURCE_SUFFIXES:
            entries = _source_entries(rel, path, selected_by_path, warnings)
        else:
            entries = _header_entries(rel, header_map, selected_by_path, warnings)
        for tu, dirs in entries:
            tu_dirs[tu] = dirs
    return tu_dirs, warnings


def run_parity_pass(parity_changed, tu_dirs, clang_tidy, build_dir, repo_root, jobs):
    """(failed, kept_total): the clang-tidy parity pass over tu_dirs, gated to changed lines."""
    line_gate = build_line_gate(parity_changed, repo_root)
    with tempfile.NamedTemporaryFile("w", suffix=".clang-tidy", delete=False, encoding="utf-8") as handle:
        handle.write(generate_tidy_config())
        config_path = Path(handle.name)
    failed = False
    kept_total = 0
    try:
        items = sorted(tu_dirs.items())
        with ThreadPoolExecutor(max_workers=jobs) as pool:
            futures = [
                pool.submit(
                    run_one_file,
                    clang_tidy,
                    config_path,
                    build_dir,
                    source,
                    dirs,
                    repo_root,
                    line_gate,
                )
                for source, dirs in items
            ]
            for (source, _dirs), future in zip(items, futures):
                try:
                    result = future.result()
                except Exception as error:  # pragma: no cover - defensive harness error
                    result = (2, "", 0, 0, [str(error)])
                result_failed, kept = _driver.report_one(source, *result, repo_root)
                failed = failed or result_failed
                kept_total += kept
    finally:
        config_path.unlink(missing_ok=True)
    return failed, kept_total


def main(argv=None):
    args = make_parser().parse_args(argv)
    repo_root = Path(args.repo_root).resolve()
    build_dir = Path(args.build_dir).resolve()

    error = validate_args(args, repo_root)
    if error is None:
        error = validate_tool(args.clang_tidy)
    if error:
        print(f"error: {error}", file=sys.stderr)
        return 2

    # The ref that reaches git is sanitize_base_ref's return value, not
    # args.base (S8705 sanitizer shape - see the function's docstring).
    try:
        base = sanitize_base_ref(args.base)
    except ValueError as problem:
        print(f"error: {problem}", file=sys.stderr)
        return 2

    changed, diff_error = changed_ranges(repo_root, base)
    if diff_error:
        print(f"error: {diff_error}", file=sys.stderr)
        return 2

    parity_changed = {
        rel: ranges
        for rel, ranges in changed.items()
        if Path(rel).suffix in CPP_SUFFIXES and is_parity_path(rel)
    }
    ignored = len(changed) - len(parity_changed)
    if not parity_changed:
        note = f" ({ignored} other file(s) outside the parity scope)" if ignored else ""
        print(f"sonar-parity: no changed first-party C++ lines{note}")
        return 0

    try:
        selected = collect_entries(build_dir, repo_root)
    except ParityError as problem:
        print(f"error: {problem}", file=sys.stderr)
        return 2
    selected_by_path = dict(selected)
    header_map = map_headers_to_tus(selected, repo_root)

    tu_dirs, warnings = collect_tu_dirs(parity_changed, selected_by_path, header_map, repo_root)
    failed = kept_total = 0
    if tu_dirs:
        failed, kept_total = run_parity_pass(
            parity_changed, tu_dirs, args.clang_tidy, build_dir, repo_root, args.jobs
        )

    for warning in warnings:
        print(f"warning: {warning}", file=sys.stderr)

    if failed:
        print(COVERAGE_NOTE)
        print(
            f"sonar-parity: {kept_total} clang-tidy diagnostic(s); "
            f"{len(tu_dirs)} translation unit(s) checked",
            file=sys.stderr,
        )
        return 1
    print(COVERAGE_NOTE)
    print(
        f"sonar-parity: clean - {len(tu_dirs)} translation unit(s), "
        f"{len(parity_changed)} changed first-party file(s) checked"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())