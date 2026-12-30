#!/usr/bin/env python3
"""Tests for scripts/check-clang-tidy.py (issue #102).

The CI check is a thin driver around clang-tidy: it selects first-party
component/demo translation units from a Clang compilation database, rejects a
database produced by another compiler, and reports only diagnostics located in
first-party sources/headers.  These tests pin those behaviours with a fake
clang-tidy so they run without Qt, Ogre, a display or clang-tidy installed.
"""

import json
import os
import stat
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
CHECKER = REPO_ROOT / "scripts" / "check-clang-tidy.py"

FAKE_TIDY = """#!/usr/bin/env python3
import os
import sys

source = sys.argv[-1]
log = os.environ.get("FAKE_TIDY_LOG")
if log:
    with open(log, "a", encoding="utf-8") as handle:
        handle.write(source + "\\n")
print(f"[1/1] (1/2) Processing file {source}.")
print(f"[1/1] (2/2) Processing file {source}.")
mode = os.environ.get("FAKE_TIDY_MODE", "clean")
if mode == "foreign":
    print("/usr/include/third_party.h:12:3: error: bad third-party call [clang-analyzer-core.NullDereference]")
    print("   12 | call();")
    print("      | ^~~~")
    sys.exit(1)
if mode == "first-party":
    print(f"{source}:3:5: error: use after move [bugprone-use-after-move]")
    print(f"    3 | use(std::move(value));")
    print("      |     ^")
    sys.exit(1)
if mode == "first-party-header":
    repo = os.environ["FAKE_TIDY_REPO"]
    print(f"{repo}/ogreqml/include/QmlPanelOverlayElement.h:10:1: error: header finding [bugprone-use-after-move]")
    sys.exit(1)
if mode == "shim":
    repo = os.environ["FAKE_TIDY_REPO"]
    print(f"{repo}/ogreqml/src/vulkan-shim/volk.h:4:1: error: shim diagnostic [bugprone-use-after-move]")
    sys.exit(1)
if mode == "tool-error":
    print(f"Error while processing {source}.")
    sys.exit(1)
if mode == "warnings-summary":
    print("874 warnings generated.")
    print("1 warning generated.")
    sys.exit(0)
if mode == "unclassified":
    print("clang-tidy: warning: unrecognized tool output")
    sys.exit(0)
if mode == "unclassified-after-foreign":
    print("/usr/include/third_party.h:12:3: error: bad third-party call [clang-analyzer-core.NullDereference]")
    print("   12 | call();")
    print("clang-tidy: warning: unrecognized tool output")
    sys.exit(0)
if mode == "first-party-relative":
    repo = os.environ["FAKE_TIDY_REPO"]
    # Real clang-tidy echoes the compile command's file token: for a relative
    # database entry the token is relative to the entry's directory, not the
    # repo root (measured with clang-tidy 23.1.7 on a relative-path entry).
    rel = os.path.relpath(
        os.path.join(repo, "ogreqml", "src", "Good.cpp"), os.path.join(repo, "build")
    )
    print(f"{rel}:3:5: error: use after move [bugprone-use-after-move]")
    print("    3 | use(std::move(value));")
    print("      |     ^")
    sys.exit(1)
if mode == "first-party-relative-second-directory":
    repo = os.environ["FAKE_TIDY_REPO"]
    # The finding-carrying compile command is the second entry, whose file
    # token is relative to its own (deeper) directory; clang-tidy echoes it
    # verbatim (measured with clang-tidy 23.1.7 on a multi-entry database).
    rel = os.path.relpath(
        os.path.join(repo, "ogreqml", "src", "Good.cpp"),
        os.path.join(repo, "other", "deep"),
    )
    print(f"{rel}:3:5: error: use after move [bugprone-use-after-move]")
    print("    3 | use(std::move(value));")
    print("      |     ^")
    sys.exit(1)
sys.exit(0)
"""


class ClangTidyCheckScriptTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        (self.root / ".clang-tidy").write_text("Checks: '-*'\\n", encoding="utf-8")
        self.fake = self.root / "fake-clang-tidy"
        self.fake.write_text(FAKE_TIDY, encoding="utf-8")
        self.fake.chmod(self.fake.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
        for rel in (
            "ogreqml/src/Good.cpp",
            "ogreqml/src/vulkan-shim/Shim.cpp",
            "ogreqml/src/vulkan-shim/volk.h",
            "demo/Main.cpp",
            "tests/Test.cpp",
            "build/autogen/Mocs.cpp",
            "third_party/Other.cpp",
        ):
            path = self.root / rel
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text("\\n", encoding="utf-8")
        self.db_dir = self.root / "build"
        self.db_dir.mkdir(exist_ok=True)
        entries = []
        for rel, compiler in (
            ("ogreqml/src/Good.cpp", "/usr/bin/clang++"),
            ("ogreqml/src/vulkan-shim/Shim.cpp", "/usr/bin/clang++"),
            ("demo/Main.cpp", "/usr/bin/clang++"),
            # The same file can appear in more than one target (the demo TU is
            # also linked into a test executable); check it once.
            ("demo/Main.cpp", "/usr/bin/clang++"),
            ("tests/Test.cpp", "/usr/bin/clang++"),
            ("build/autogen/Mocs.cpp", "/usr/bin/clang++"),
            ("third_party/Other.cpp", "/usr/bin/clang++"),
        ):
            entries.append(
                {
                    "directory": str(self.db_dir),
                    "command": f"{compiler} -c {self.root / rel}",
                    "file": str(self.root / rel),
                }
            )
        self.write_db(entries)

    def tearDown(self):
        self.tmp.cleanup()

    def write_db(self, entries):
        (self.db_dir / "compile_commands.json").write_text(json.dumps(entries), encoding="utf-8")

    def run_checker(self, mode="clean", extra_args=None):
        log = self.root / "invocations.log"
        env = os.environ.copy()
        env["FAKE_TIDY_LOG"] = str(log)
        env["FAKE_TIDY_MODE"] = mode
        env["FAKE_TIDY_REPO"] = str(self.root)
        command = [
            sys.executable,
            str(CHECKER),
            "--repo-root",
            str(self.root),
            "--build-dir",
            str(self.db_dir),
            "--clang-tidy",
            str(self.fake),
            *(extra_args or []),
        ]
        result = subprocess.run(command, capture_output=True, text=True, env=env, check=False)
        return result, log.read_text(encoding="utf-8").splitlines() if log.exists() else []

    def test_lists_only_component_and_demo_translation_units(self):
        result, invoked = self.run_checker(extra_args=["--list-files"])
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(invoked, [])
        self.assertEqual(
            result.stdout.splitlines(),
            ["demo/Main.cpp", "ogreqml/src/Good.cpp"],
        )

    def test_rejects_non_clang_compilation_database(self):
        entries = json.loads((self.db_dir / "compile_commands.json").read_text(encoding="utf-8"))
        for entry in entries:
            entry["command"] = entry["command"].replace("/usr/bin/clang++", "/usr/bin/g++")
        self.write_db(entries)
        result, invoked = self.run_checker()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("clang", result.stderr.lower())
        self.assertEqual(invoked, [])

    def test_ignores_third_party_header_diagnostics(self):
        result, invoked = self.run_checker(mode="foreign")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(len(invoked), 2)
        self.assertNotIn("third_party.h", result.stdout)

    def test_excludes_vendored_shim_diagnostics(self):
        result, _ = self.run_checker(mode="shim")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertNotIn("volk.h", result.stdout)

    def test_fails_on_first_party_diagnostic(self):
        result, _ = self.run_checker(mode="first-party")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("bugprone-use-after-move", result.stdout)

    def test_ignores_progress_noise_from_multiple_compile_commands(self):
        result, _ = self.run_checker()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertNotIn("Processing file", result.stdout)

    def test_fails_on_first_party_header_diagnostic(self):
        result, _ = self.run_checker(mode="first-party-header")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("QmlPanelOverlayElement.h", result.stdout)
        self.assertIn("bugprone-use-after-move", result.stdout)

    def test_ignores_warnings_generated_summary(self):
        result, _ = self.run_checker(mode="warnings-summary")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertNotIn("warnings generated", result.stdout)
        self.assertNotIn("warnings generated", result.stderr)

    def test_fails_on_clang_tidy_tool_error(self):
        result, _ = self.run_checker(mode="tool-error")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("Error while processing", result.stderr)

    def test_fails_on_unclassified_clang_tidy_output(self):
        result, _ = self.run_checker(mode="unclassified")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("unrecognized tool output", result.stderr)

    def test_fails_on_unclassified_output_after_a_dropped_diagnostic(self):
        # Fail-closed must hold even while a diagnostic block is open: an
        # unexpected tool output line after a third-party diagnostic must be
        # recorded, not swallowed as continuation text of the dropped block.
        result, _ = self.run_checker(mode="unclassified-after-foreign")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("unrecognized tool output", result.stderr)

    def test_classifies_relative_diagnostic_paths_against_the_compile_directory(self):
        # A relative-path database entry makes clang-tidy echo relative
        # diagnostic tokens (relative to the entry's directory); they must be
        # resolved against the compile directory, not the repo root, or a
        # first-party finding is misclassified as third-party (measured with
        # clang-tidy 23.1.7: relative entry exited 0 "clean" before the fix).
        entries = json.loads((self.db_dir / "compile_commands.json").read_text(encoding="utf-8"))
        for entry in entries:
            if entry["file"] == str(self.root / "ogreqml" / "src" / "Good.cpp"):
                entry["file"] = os.path.relpath(entry["file"], str(self.db_dir))
                entry["command"] = f"/usr/bin/clang++ -c {entry['file']}"
        self.write_db(entries)
        result, _ = self.run_checker(mode="first-party-relative")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("bugprone-use-after-move", result.stdout)

    def test_reports_a_finding_echoed_with_the_second_directorys_relative_token(self):
        # One source, two database entries in different directories; the
        # finding-carrying command is the second entry, so clang-tidy echoes
        # its file token relative to the second (deeper) directory. The token
        # must resolve against that entry's directory, or the finding is
        # dropped as third-party (measured with clang-tidy 23.1.7: exit 0
        # "clean" before the fix on the equivalent real-tool database).
        (self.root / "other" / "deep").mkdir(parents=True, exist_ok=True)
        entries = json.loads((self.db_dir / "compile_commands.json").read_text(encoding="utf-8"))
        entries.append(
            {
                "directory": str(self.root / "other" / "deep"),
                "command": "/usr/bin/clang++ -DUSE_BAD=1 -c ../../ogreqml/src/Good.cpp",
                "file": str(self.root / "ogreqml" / "src" / "Good.cpp"),
            }
        )
        self.write_db(entries)
        result, _ = self.run_checker(mode="first-party-relative-second-directory")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("bugprone-use-after-move", result.stdout)


if __name__ == "__main__":
    unittest.main()
