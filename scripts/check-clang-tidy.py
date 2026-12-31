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


def set_first_party_roots(roots):
    """Override the first-party scope used by the path classification below.

    scripts/check-sonar-parity.py imports this driver and reuses its output
    filtering for a scope that also covers tests/; the mandatory gate keeps
    the module default (component + demo) unchanged.
    """
    global FIRST_PARTY_ROOTS
    FIRST_PARTY_ROOTS = tuple(roots)


DIAGNOSTIC_RE = re.compile(
    r"^(?P<path>[^:]+):(?P<line>\d+):(?P<column>\d+): (?P<severity>warning|error|note): (?P<message>.*)$"
)
# clang-tidy prints progress per matching compile command even with --quiet, and
# some packaged versions (Ubuntu 26.04) also print a compiler summary line; both
# are noise, not diagnostics.
PROGRESS_RE = re.compile(r"^\[\d+/\d+\](?: \(\d+/\d+\))? Processing file ")
WARNINGS_GENERATED_RE = re.compile(r"^\d+ warnings? generated\.$")


class DriverError(Exception):
    pass


def normalize_repo_path(path, base):
    """Resolve a path from the database or clang-tidy output against `base`.

    Database entries are resolved against the repo root; diagnostic paths are
    resolved against the compile command's directory, because clang-tidy echoes
    the file token as written in the compile command (measured: a relative
    database entry makes clang-tidy 23.1.7 emit paths relative to the entry's
    directory, not the repo root).
    """
    path = Path(path)
    if not path.is_absolute():
        path = base / path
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


def entry_compile_directory(entry, build_dir, repo_root):
    """The entry's working directory as an absolute path.

    The compilation database spec makes relative paths in a compile command
    relative to the entry's directory; a relative `directory` value itself is
    interpreted against the repo root, mirroring normalize_repo_path.
    """
    directory = Path(entry.get("directory", build_dir))
    if not directory.is_absolute():
        directory = repo_root / directory
    return directory


def record_selected(selected_by_path, path, compiler, directory):
    """Record one database entry for `path`, keeping every distinct directory.

    clang-tidy analyses every compile command matching a source in a single
    invocation and echoes each command's file token (measured with clang-tidy
    23.1.7 on a two-entry database: `[1/1] (1/2)`/`(2/2)` progress lines and a
    finding enabled only by the second command), so every entry's directory is
    kept as a diagnostic-path resolution candidate; the first entry's compiler
    is representative for the Clang check.
    """
    existing = selected_by_path.get(path)
    if existing is None:
        selected_by_path[path] = (compiler, [directory])
    elif directory not in existing[1]:
        existing[1].append(directory)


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
        directory = entry_compile_directory(entry, build_dir, repo_root)
        if not Path(file_name).is_absolute():
            file_name = directory / file_name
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
        # clang-tidy echoes the compile command's file token in diagnostics, so
        # relative diagnostic paths must be resolved against the entry's
        # directory (the compilation database spec's working directory), not
        # the repo root; a source compiled in several directories keeps every
        # directory as a resolution candidate.
        # A source can be compiled into several targets (the demo TUs are also
        # linked into tests); clang-tidy checks the file itself, so one
        # invocation covers every matching command.
        record_selected(selected_by_path, path, compiler, directory)

    selected = sorted(selected_by_path.items(), key=lambda item: item[0])
    if not selected:
        raise DriverError(
            f"no first-party component/demo translation units found in {database} "
            f"(repo root {repo_root})"
        )
    return selected


def is_tool_error_line(raw):
    return "Error while processing" in raw or raw.startswith("clang-tidy: error:")


class OutputFilter:
    """Collect clang-tidy output into first-party diagnostic blocks."""

    def __init__(self, repo_root, compile_dirs, line_gate=None):
        self.repo_root = repo_root
        # Relative diagnostic paths are tokens from the compile commands and
        # are resolved against the entry directories (see
        # resolve_diagnostic_path and normalize_repo_path).
        self.compile_dirs = compile_dirs
        # Optional callable (normalized absolute path, line) -> bool. When set,
        # first-party diagnostics outside the gate's ranges are dropped too;
        # the Sonar-parity gate uses it to keep only changed lines.
        self.line_gate = line_gate
        self.kept_blocks = []
        self.current_lines = []
        self.current_keep = False
        self.current_is_diagnostic = False
        self.tool_errors = []
        self.kept_diagnostics = 0
        self.dropped_diagnostics = 0

    def resolve_diagnostic_path(self, raw_path):
        """Resolve one diagnostic path against the source's compile directories.

        clang-tidy echoes each compile command's file token verbatim, so a
        source with entries in several directories produces tokens relative to
        different bases; the first candidate that lands inside a first-party
        root wins, otherwise the first candidate's resolution is used (third-
        party paths are dropped as before).
        """
        path = Path(raw_path)
        if path.is_absolute():
            return os.path.normpath(os.path.abspath(str(path)))
        for base in self.compile_dirs:
            candidate = normalize_repo_path(path, base)
            if is_first_party_file(candidate, self.repo_root):
                return candidate
        return normalize_repo_path(path, self.compile_dirs[0])

    def consume(self, raw):
        if PROGRESS_RE.match(raw) or WARNINGS_GENERATED_RE.match(raw):
            return
        if is_tool_error_line(raw):
            self.tool_errors.append(raw)
            return
        match = DIAGNOSTIC_RE.match(raw)
        if match:
            self.consume_diagnostic(raw, match)
            return
        self.consume_continuation(raw)

    def consume_diagnostic(self, raw, match):
        if match.group("severity") == "note":
            self.consume_note(raw)
            return
        self.flush()
        path = self.resolve_diagnostic_path(match.group("path"))
        self.current_lines = [raw]
        keep = is_first_party_file(path, self.repo_root)
        if keep and self.line_gate is not None:
            keep = self.line_gate(path, int(match.group("line")))
        self.current_keep = keep
        self.current_is_diagnostic = True

    def consume_note(self, raw):
        if self.current_lines:
            self.current_lines.append(raw)
        else:
            self.tool_errors.append(raw)

    def consume_continuation(self, raw):
        # Only indented source-excerpt/caret/fix-it lines continue a diagnostic
        # block. Any other unexpected non-empty output is a tool error even
        # while a block is open, so noise placed after a (possibly dropped)
        # diagnostic cannot defeat the fail-closed behaviour.
        if self.current_lines and raw[:1].isspace():
            self.current_lines.append(raw)
            return
        if raw.strip():
            self.tool_errors.append(raw)

    def flush(self):
        if not self.current_lines:
            return
        if self.current_keep:
            self.kept_blocks.append("\n".join(self.current_lines))
            if self.current_is_diagnostic:
                self.kept_diagnostics += 1
        elif self.current_is_diagnostic:
            self.dropped_diagnostics += 1
        self.current_lines = []

    def finish(self):
        self.flush()
        return (
            "\n".join(self.kept_blocks),
            self.kept_diagnostics,
            self.dropped_diagnostics,
            self.tool_errors,
        )


def filter_output(output, repo_root, compile_dirs, line_gate=None):
    """Keep diagnostic blocks in first-party files; drop third-party headers.

    Anything that is not progress/summary noise, a diagnostic block or an
    indented continuation line is collected as a tool error, so unexpected
    clang-tidy output fails closed instead of being silently printed and
    ignored — including output that follows an open diagnostic block.

    `line_gate`, when given, is an extra (normalized absolute path, line) ->
    bool predicate applied after the first-party check.

    Returns (filtered_text, diagnostic_count, dropped_count, tool_errors).
    """
    output_filter = OutputFilter(repo_root, compile_dirs, line_gate=line_gate)
    for raw in output.splitlines():
        output_filter.consume(raw)
    return output_filter.finish()


def run_one_file(clang_tidy, config_file, build_dir, source, compile_dirs, repo_root):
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
    filtered, kept, dropped, tool_errors = filter_output(process.stdout, repo_root, compile_dirs)
    return process.returncode, filtered, kept, dropped, tool_errors


def make_parser():
    parser = argparse.ArgumentParser(description="Run the mandatory clang-tidy correctness gate")
    parser.add_argument("--build-dir", default="build", help="CMake build directory with compile_commands.json")
    parser.add_argument("--repo-root", default=str(Path(__file__).resolve().parent.parent))
    parser.add_argument("--clang-tidy", default=os.environ.get("CLANG_TIDY") or shutil.which("clang-tidy") or "clang-tidy")
    parser.add_argument("--jobs", type=int, default=min(4, os.cpu_count() or 1))
    parser.add_argument("--list-files", action="store_true", help="print selected translation units and exit")
    return parser


def validate_args(args, repo_root):
    if not repo_root.is_dir():
        return f"repo root does not exist: {repo_root}"
    if args.jobs < 1:
        return "--jobs must be >= 1"
    return None


def validate_config_and_tool(clang_tidy, config_file):
    if not config_file.is_file():
        return f"missing {config_file}"
    if shutil.which(clang_tidy) is None and not Path(clang_tidy).is_file():
        return f"clang-tidy executable not found: {clang_tidy}"
    return None


def run_checks(clang_tidy, config_file, build_dir, selected, repo_root, jobs):
    results = []
    with ThreadPoolExecutor(max_workers=jobs) as pool:
        futures = [
            pool.submit(run_one_file, clang_tidy, config_file, build_dir, source, compile_dirs, repo_root)
            for source, (_compiler, compile_dirs) in selected
        ]
        for (source, _), future in zip(selected, futures):
            try:
                result = future.result()
            except Exception as error:  # pragma: no cover - defensive harness error
                result = (2, "", 0, 0, [str(error)])
            results.append((source, *result))
    return results


def report_one(source, code, filtered, kept, dropped, tool_errors, repo_root):
    rel = relative_to_repo(source, repo_root)
    if filtered:
        print(filtered)
    failed = bool(tool_errors)
    for line in tool_errors:
        print(f"{rel}: {line}", file=sys.stderr)
    if kept:
        failed = True
    elif code not in (0, 1):
        failed = True
        print(f"error: clang-tidy exited {code} while checking {rel}", file=sys.stderr)
    elif code == 1 and dropped == 0:
        failed = True
        print(
            f"error: clang-tidy exited 1 while checking {rel} without a first-party diagnostic",
            file=sys.stderr,
        )
    return failed, kept


def report_results(results, repo_root):
    failed = False
    total_diagnostics = 0
    for result in results:
        result_failed, kept = report_one(*result, repo_root)
        failed = failed or result_failed
        total_diagnostics += kept
    return failed, total_diagnostics


def main(argv=None):
    args = make_parser().parse_args(argv)
    repo_root = Path(args.repo_root).resolve()
    build_dir = Path(args.build_dir).resolve()
    error = validate_args(args, repo_root)
    if error:
        print(f"error: {error}", file=sys.stderr)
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
    error = validate_config_and_tool(args.clang_tidy, config_file)
    if error:
        print(f"error: {error}", file=sys.stderr)
        return 2

    results = run_checks(args.clang_tidy, config_file, build_dir, selected, repo_root, args.jobs)
    failed, total_diagnostics = report_results(results, repo_root)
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
