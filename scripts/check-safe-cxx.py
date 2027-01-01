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
CHECKED_FILES = (
    "ogreqml/src/RenderTargetRules.h",
    "ogreqml/src/PixelLayout.h",
    "ogreqml/src/FusedReadback.h",
    "ogreqml/src/ThreadedHandover.h",
)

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
CODE_RE = re.compile(r"\[([A-Z]+\d+)\]\s*$")
UNSAFE_RE = re.compile(r"\b__unsafe\b")
VERSION_RE = re.compile(r"\bSafe C (?P<version>\S+)")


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


def splice_lines(text):
    """Apply C++ translation phase 2: remove backslash-newline splices.

    Tokens such as `__un\\` + newline + `safe` become `__unsafe`, and a `//`
    comment continued by a trailing backslash keeps running onto the next line.
    """
    return text.replace("\\\r\n", "").replace("\\\n", "")


def strip_comments(text):
    """Blank out C++ comments and literal bodies, preserving newlines.

    Blanking literals (not just comments) keeps `__unsafe` inside a string or
    character literal from being mistaken for a real escape hatch. Line numbers
    must survive too, so newlines inside blanks are kept. The scanner is split
    into one small step per token kind to stay readable (Sonar S3776).
    """
    out = []
    i = 0
    while i < len(text):
        i = _scan_one(text, i, out)
    return "".join(out)


def _scan_one(text, i, out):
    """Consume the token starting at text[i] (line comment, block comment,
    number, literal or plain character), appending its blanked stand-in to
    `out`; return the index to continue scanning at."""
    if text.startswith("//", i):
        return _skip_line_comment(text, i, out)
    if text.startswith("/*", i):
        return _skip_block_comment(text, i, out)
    if text[i].isdigit() or (text[i] == "." and i + 1 < len(text) and text[i + 1].isdigit()):
        return _skip_number(text, i, out)
    if text[i] == '"':
        if _raw_string_prefix_start(text, i) is not None:
            return _skip_raw_string(text, i, out)
        return _skip_literal(text, i, out)
    if text[i] == "'":
        return _skip_literal(text, i, out)
    out.append(text[i])
    return i + 1


def _skip_number(text, i, out):
    """Consume a C++ pp-number token, keeping its characters as they are.

    Apostrophes inside a numeric token (`1'000`, `0xAB'CD`) are digit
    separators, so consuming the token first keeps them from opening a bogus
    character literal that would blank the rest of the file.
    """
    j = i
    while j < len(text):
        ch = text[j]
        if ch.isalnum() or ch in "_.'":
            out.append(ch)
            j += 1
        elif ch in "+-" and j > i and text[j - 1] in "eEpP":
            out.append(ch)
            j += 1
        else:
            break
    return j


def _skip_line_comment(text, i, out):
    end = text.find("\n", i)
    if end == -1:
        return len(text)  # a line comment runs to EOF
    out.append("\n")
    return end + 1


def _skip_block_comment(text, i, out):
    end = text.find("*/", i + 2)
    if end == -1:
        return len(text)  # an unterminated block comment swallows the rest
    out.append(re.sub(r"[^\n]", " ", text[i : end + 2]))
    return end + 2


def _raw_string_prefix_start(text, quote_index):
    """Return the prefix start of a raw string literal ending at `quote_index`,
    or None when the quote is an ordinary string literal.

    Handles `R"`, `u8R"`, `uR"`, `UR"` and `LR"`, provided the prefix is not
    glued to a preceding identifier character.
    """
    for prefix in ("u8R", "uR", "UR", "LR", "R"):
        start = quote_index - len(prefix)
        if start >= 0 and text[start:quote_index] == prefix:
            if start == 0 or not (text[start - 1].isalnum() or text[start - 1] == "_"):
                return start
    return None


def _skip_raw_string(text, i, out):
    """Blank a raw string literal: `R"delim(...)delim"` runs to its matching
    `)delim"` and may contain quotes and newlines."""
    open_paren = text.find("(", i + 1)
    if open_paren == -1:
        out.append(" ")
        return len(text)  # malformed prefix; blank to EOF rather than guess
    delimiter = text[i + 1 : open_paren]
    closing = ")" + delimiter + '"'
    close_at = text.find(closing, open_paren + 1)
    end = len(text) if close_at == -1 else close_at + len(closing)
    out.append(re.sub(r"[^\n]", " ", text[i:end]))
    return end


def _skip_literal(text, i, out):
    # The loop is bounded by len(text) only and returns early at the closing
    # quote: Sonar S6680 flags loop *conditions* that compare against file
    # content (the quote char), so the quote check lives in the body.
    quote = text[i]
    out.append(" ")
    i += 1
    while i < len(text):
        if text[i] == "\\" and i + 1 < len(text):
            # Escape sequence: blank both characters, keep a newline.
            out.append("\n" if text[i + 1] == "\n" else " ")
            out.append(" ")
            i += 2
        elif text[i] == quote:
            out.append(" ")  # the closing quote
            return i + 1
        else:
            out.append("\n" if text[i] == "\n" else " ")
            i += 1
    return len(text)  # an unterminated literal blanks to EOF


def contains_unsafe(text):
    return UNSAFE_RE.search(strip_comments(splice_lines(text))) is not None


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


def build_command(compiler, repo_root):
    # The header reaches the compiler on stdin, so the command does not depend
    # on which file is checked (no unused parameter - Sonar S1172).
    include_dir = Path(repo_root).resolve() / "ogreqml" / "src"
    return [str(compiler), *SAFE_CXX_FLAGS, f"-I{include_dir}", "-x", "c++", "-"]


def verify_version(compiler):
    """Reject anything that is not the pinned Safe C++ release.

    The compiler path is operator-supplied (SAFECXX env or --install-dir) and
    argv is a list, so no shell is involved; this version gate runs before any
    check uses the compiler. Sonar's S8701 taint source is the CLI arguments,
    which is exactly what the gate is meant to run - hence the suppression.
    """
    result = subprocess.run([str(compiler), "--version"], capture_output=True, text=True, check=False)  # NOSONAR
    output = result.stdout + result.stderr
    match = VERSION_RE.search(output)
    if result.returncode != 0 or match is None or match.group("version") != EXPECTED_VERSION:
        raise DriverError(
            f"{compiler} is not the pinned Safe C++ release "
            f"({RELEASE_TAG}, Safe C {EXPECTED_VERSION}):\n{output.strip()}"
        )


def check_one(compiler, header_rel, repo_root):
    cmd = build_command(compiler, repo_root)
    tu = tu_for(header_rel)
    # List argv, no shell; the taint source is again the operator's CLI
    # arguments (Sonar S8701) - the driver exists to run that toolchain.
    result = subprocess.run(cmd, input=tu, capture_output=True, text=True, check=False)  # NOSONAR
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
    except OSError as exc:
        # URLError is an OSError subclass, so one catch covers transport and
        # file errors alike (Sonar S5713).
        raise DriverError(f"could not download {url}: {exc}") from exc
    actual = sha256_of(dest)
    if actual != expected_sha256:
        raise DriverError(f"checksum mismatch for {name}: expected {expected_sha256}, got {actual}")


def is_within(path, root):
    """Python 3.8-compatible containment check (Path.is_relative_to is 3.9+)."""
    try:
        path.relative_to(root)
    except ValueError:
        return False
    return True


def extract_tarball(archive, dest):
    dest_root = Path(dest).resolve()
    try:
        with tarfile.open(archive, "r:gz") as tar:
            # filter="data" (Python >= 3.12) rejects absolute paths, traversal
            # and symlink/hardlink escapes; check member names before extraction
            # so a bad archive fails with a clear diagnostic on older Pythons
            # too (where the fallback extraction has no filter argument).
            for member in tar.getmembers():
                if not is_within((dest_root / member.name).resolve(), dest_root):
                    raise DriverError(f"unsafe path in tarball: {member.name}")
            if hasattr(tarfile, "data_filter"):
                tar.extractall(dest, filter="data")
            else:
                tar.extractall(dest)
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


def check_file(compiler, rel, repo_root):
    """Gate-check one checked file and print its report.

    Returns (errors, warnings, failed). The per-file verdicts used to live
    inline in main(); keeping them here keeps main() under the complexity
    limit (Sonar S3776) and each file's report together.
    """
    path = Path(repo_root) / rel
    # `rel` is one of the CHECKED_FILES entries that checked_files() resolved
    # and confined to ogreqml/src; Sonar's S8707 taint source is the CLI
    # --repo-root argument, which is the operator's own checkout.
    text = path.read_text(encoding="utf-8")  # NOSONAR
    if contains_unsafe(text):
        print(f"FAIL {rel}: __unsafe escape hatch in a checked file")
        return 0, 0, True
    rc, diags, output, cmd = check_one(compiler, rel, repo_root)
    errors = error_count(diags)
    warnings = warning_count(diags)
    print(f"CHECK {rel}")
    # Display only - the command list is never handed to a shell (Sonar S8701
    # flags the tainted `cmd` flowing into any command-string construction).
    print(f"  command: {shlex.join(cmd)}")  # NOSONAR
    print(f"  exit status: {rc}")
    print(f"  {errors} error(s), {warnings} warning(s)")
    if output.strip():
        for line in output.splitlines():
            print(f"  | {line}")
    if rc != 0 or errors:
        if rc != 0 and not errors:
            print(f"  FAIL {rel}: tool error (exit {rc}) with no parsed diagnostics")
        return errors, warnings, True
    return errors, warnings, False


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
            errors, warnings, file_failed = check_file(compiler, rel, args.repo_root)
            total_errors += errors
            total_warnings += warnings
            failure = failure or file_failed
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
