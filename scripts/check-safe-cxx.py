#!/usr/bin/env python3
"""Run the scoped Safe C++ check-only gate (issue #106).

The gate is deliberately narrow and deterministic:

* The pinned toolchain is `safe-c-v0.5.32` (Safe C++ 0.5.32, Clang 24.0.0git,
  Linux x86-64, glibc >= 2.35). A local compiler or an isolated downloaded
  release may be used; both must report the pinned version.
* Only the explicitly named Qt/Ogre-free first-party headers in CHECKED_FILES
  are checked. Each header is checked through a one-line translation unit on
  stdin with `-fsafe-cxx -fsyntax-only -fsafe-c-bounds=proven -std=c++20
  -ferror-limit=0`, so no object file is produced and no build tree is needed.
* Checked files must not contain `__unsafe` escape hatches: an escape hatch
  would turn a checked file into trusted code while keeping it in the gate's
  scope. Third-party Qt/Ogre/Vulkan/GL code is never checked here.
* Any Safe C++ error diagnostic, `__unsafe` use, version mismatch, checksum
  mismatch or tool failure fails closed.

Usage:
    SAFECXX=/path/to/safec++ scripts/check-safe-cxx.py
    scripts/check-safe-cxx.py --install-dir "$RUNNER_TEMP/safec-v0.5.32"
"""

import argparse
import hashlib
import os
import re
import shlex
import shutil
import subprocess
import sys
import tarfile
import tempfile
import urllib.error
import urllib.request
from pathlib import Path

RELEASE_TAG = "safe-c-v0.5.32"
EXPECTED_VERSION = "0.5.32"
ASSET_URL = f"https://github.com/safe-c-project/safe-c/releases/download/{RELEASE_TAG}/"
TARBALL_NAME = "safe-c-linux-x86_64.tar.gz"
TARBALL_SHA256 = "84099e5d9c83bf6b674fc1f85389134b9a2193083616210cdbd33601dd8b69d7"
STD_HEADERS_NAME = "safe-cxx-std-headers.tar.gz"
STD_HEADERS_SHA256 = "a32fbcbc83b0e315f79e7978c25eb3627aa3f00ec41264641a0aee5c8d526f51"
TOOLCHAIN_SUBDIR = "safe-c-linux-x86_64"

# The exact checked files. Adding a file here is a deliberate decision: it must
# be first-party, Qt/Ogre-free and free of __unsafe escape hatches. See
# docs/SAFE_CXX_PILOT.md for the measured scope and the exclusion rationale.
CHECKED_FILES = ("ogreqml/src/RenderTargetRules.h",)

SAFE_CXX_FLAGS = (
    "-fsafe-cxx",
    "-fsyntax-only",
    "-fsafe-c-bounds=proven",
    "-std=c++20",
    "-ferror-limit=0",
)
DIAGNOSTIC_RE = re.compile(
    r"^(?P<path>[^:]+):(?P<line>\d+):(?P<column>\d+): (?P<severity>fatal error|error|warning): (?P<message>.*)$"
)
CODE_RE = re.compile(r"\[([A-Z]+[0-9]+)\]\s*$")
UNSAFE_RE = re.compile(r"\b__unsafe\b")


class DriverError(Exception):
    pass


def checked_files(repo_root):
    """Resolve the explicitly named checked files, rejecting missing/out-of-scope paths."""
    files = []
    for rel in CHECKED_FILES:
        path = (Path(repo_root) / rel).resolve()
        if not path.is_file():
            raise DriverError(f"checked file is missing: {rel}")
        try:
            within = path.relative_to(Path(repo_root).resolve() / "ogreqml" / "src")
        except ValueError as exc:
            raise DriverError(f"checked file is outside ogreqml/src: {rel}") from exc
        if within.is_absolute() or ".." in within.parts:
            raise DriverError(f"checked file is outside ogreqml/src: {rel}")
        files.append(rel)
    return files


def is_digit_separator(text, i):
    """C++ single quotes between digits are digit separators, not char literals."""
    return i > 0 and i + 1 < len(text) and text[i - 1].isdigit() and text[i + 1].isdigit()


def strip_comments(text):
    """Blank out C++ comments and literal bodies, preserving newlines.

    Blanking literals (not just comments) keeps `__unsafe` inside a string or
    character literal from being mistaken for a real escape hatch.
    """
    out = []
    i = 0
    n = len(text)
    while i < n:
        ch = text[i]
        if ch == '"' or (ch == "'" and not is_digit_separator(text, i)):
            quote = ch
            out.append(" ")
            i += 1
            while i < n and text[i] != quote:
                if text[i] == "\\" and i + 1 < n:
                    out.append("\n" if text[i + 1] == "\n" else " ")
                    out.append(" ")
                    i += 2
                    continue
                out.append("\n" if text[i] == "\n" else " ")
                i += 1
            if i < n:
                out.append(" ")
                i += 1
        elif text.startswith("//", i):
            end = text.find("\n", i)
            if end == -1:
                break
            out.append("\n")
            i = end + 1
        elif text.startswith("/*", i):
            end = text.find("*/", i + 2)
            if end == -1:
                break
            out.append(re.sub(r"[^\n]", " ", text[i : end + 2]))
            i = end + 2
        else:
            out.append(ch)
            i += 1
    return "".join(out)


def contains_unsafe(text):
    return UNSAFE_RE.search(strip_comments(text)) is not None


def parse_diagnostics(output):
    """Parse compiler error/warning lines; notes and summary lines are ignored."""
    diags = []
    for line in output.splitlines():
        match = DIAGNOSTIC_RE.match(line)
        if not match:
            continue
        message = match.group("message")
        code_match = CODE_RE.search(message)
        severity = match.group("severity")
        diags.append(
            {
                "path": match.group("path"),
                "line": int(match.group("line")),
                "column": int(match.group("column")),
                "severity": "error" if severity == "fatal error" else severity,
                "message": message,
                "code": code_match.group(1) if code_match else "",
            }
        )
    return diags


def error_count(diags):
    return sum(1 for diag in diags if diag["severity"] == "error")


def warning_count(diags):
    return sum(1 for diag in diags if diag["severity"] == "warning")


def tu_for(header_rel):
    """A minimal translation unit that includes one checked header."""
    return f'#include "{Path(header_rel).name}"\n'


def build_command(compiler, header_rel, repo_root):
    include_dir = Path(repo_root).resolve() / "ogreqml" / "src"
    return [str(compiler), *SAFE_CXX_FLAGS, f"-I{include_dir}", "-x", "c++", "-"]


def verify_version(compiler):
    result = subprocess.run([str(compiler), "--version"], capture_output=True, text=True, check=False)
    output = result.stdout + result.stderr
    if result.returncode != 0 or f"Safe C {EXPECTED_VERSION}" not in output:
        raise DriverError(
            f"{compiler} is not the pinned Safe C++ release ({RELEASE_TAG}, Safe C {EXPECTED_VERSION}):\n{output.strip()}"
        )


def check_one(compiler, header_rel, repo_root):
    cmd = build_command(compiler, header_rel, repo_root)
    result = subprocess.run(cmd, input=tu_for(header_rel), capture_output=True, text=True, check=False)
    return result.returncode, parse_diagnostics(result.stdout + result.stderr), result.stdout + result.stderr, cmd


def sha256_of(path):
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for chunk in iter(lambda: handle.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def download_asset(name, expected_sha256, dest):
    url = ASSET_URL + name
    try:
        with urllib.request.urlopen(url, timeout=600) as response, open(dest, "wb") as handle:
            shutil.copyfileobj(response, handle)
    except (urllib.error.URLError, OSError) as exc:
        raise DriverError(f"could not download {url}: {exc}") from exc
    actual = sha256_of(dest)
    if actual != expected_sha256:
        raise DriverError(f"checksum mismatch for {name}: expected {expected_sha256}, got {actual}")


def extract_tarball(archive, dest):
    try:
        with tarfile.open(archive, "r:gz") as tar:
            # filter="data" (Python >= 3.12) rejects absolute paths, traversal
            # and symlink/hardlink escapes; check member names before extraction
            # so a bad archive fails with a clear diagnostic.
            for member in tar.getmembers():
                target = (Path(dest) / member.name).resolve()
                if not target.is_relative_to(Path(dest).resolve()):
                    raise DriverError(f"unsafe path in tarball: {member.name}")
            tar.extractall(dest, filter="data")
    except tarfile.TarError as exc:
        raise DriverError(f"could not extract {archive}: {exc}") from exc


def install_toolchain(install_dir):
    """Download and unpack the pinned release into an isolated directory."""
    root = Path(install_dir).resolve() / RELEASE_TAG
    compiler = root / TOOLCHAIN_SUBDIR / "bin" / "safec++"
    if compiler.is_file():
        verify_version(compiler)
        return compiler
    root.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as work:
        tarball = Path(work) / TARBALL_NAME
        headers = Path(work) / STD_HEADERS_NAME
        download_asset(TARBALL_NAME, TARBALL_SHA256, tarball)
        download_asset(STD_HEADERS_NAME, STD_HEADERS_SHA256, headers)
        extract_tarball(tarball, root)
        extract_tarball(headers, root)
    if not compiler.is_file():
        raise DriverError(f"pinned toolchain did not provide bin/safec++ in {root}")
    verify_version(compiler)
    return compiler


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--safec++", dest="safecxx", default=os.environ.get("SAFECXX"))
    parser.add_argument("--install-dir", default=os.environ.get("SAFECXX_INSTALL_DIR"))
    parser.add_argument("--repo-root", default=str(Path(__file__).resolve().parent.parent))
    args = parser.parse_args(argv)

    try:
        compiler = args.safecxx or (install_toolchain(args.install_dir) if args.install_dir else None)
        if not compiler:
            raise DriverError(
                "no pinned Safe C++ toolchain: set SAFECXX=/path/to/safec++ or "
                f"--install-dir DIR to download {RELEASE_TAG} into an isolated directory"
            )
        verify_version(compiler)
        files = checked_files(args.repo_root)
        total_errors = 0
        total_warnings = 0
        failure = False
        print(f"toolchain: {RELEASE_TAG} (Safe C {EXPECTED_VERSION})")
        print(f"checked files: {len(files)}")
        for rel in files:
            path = Path(args.repo_root) / rel
            if contains_unsafe(path.read_text(encoding="utf-8")):
                print(f"FAIL {rel}: __unsafe escape hatch in a checked file")
                failure = True
                continue
            rc, diags, output, cmd = check_one(compiler, rel, args.repo_root)
            errors = error_count(diags)
            warnings = warning_count(diags)
            total_errors += errors
            total_warnings += warnings
            print(f"CHECK {rel}")
            print(f"  command: {shlex.join(cmd)}")
            print(f"  exit status: {rc}")
            print(f"  {errors} error(s), {warnings} warning(s)")
            if output.strip():
                for line in output.splitlines():
                    print(f"  | {line}")
            if rc != 0 or errors:
                failure = True
                if rc != 0 and not errors:
                    print(f"  FAIL {rel}: tool error (exit {rc}) with no parsed diagnostics")
        print(f"summary: {len(files)} checked file(s), {total_errors} error(s), {total_warnings} warning(s)")
        if failure:
            print("Safe C++ check FAILED")
            return 1
        print("Safe C++ check PASSED")
        return 0
    except DriverError as exc:
        print(f"Safe C++ check FAILED: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
