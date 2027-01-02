#!/usr/bin/env python3
"""Tests for scripts/check-sonar-parity.py (issue #101).

The parity check is a diff-aware local gate that re-runs the existing clang-tidy
checks mirroring the SonarCloud rule classes PR #113 exposed (constructor member
assignment, cognitive complexity, reinterpret casts) against the lines a pull
request would change, before CI reports them late.  It writes no check logic of
its own.  These tests pin the diff parsing, the changed-line scoping and the
clang-tidy driver behaviour with a fake clang-tidy and a throwaway git
repository, so they run without clang-tidy, Qt, Ogre, a display or a GPU.
"""

import importlib.util
import json
import os
import stat
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
PARITY = REPO_ROOT / "scripts" / "check-sonar-parity.py"
DRIVER = REPO_ROOT / "scripts" / "check-clang-tidy.py"


def load_module(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


# The fake clang-tidy logs every invocation (argv, generated config) and
# replays a scripted output mode. FAKE_TIDY_DIAG_LINE / FAKE_TIDY_DIAG_PATH
# control where the "diagnostic" mode emits its single warning, so tests can
# exercise the changed-line gating (inside vs outside the diff ranges).
FAKE_TIDY = """#!/usr/bin/env python3
import os
import sys

argv = sys.argv[1:]
log = os.environ.get("FAKE_TIDY_LOG")
source = argv[-1]
config_text = ""
if log:
    with open(log, "a", encoding="utf-8") as handle:
        handle.write("INVOKED " + source + "\\n")
    if "--config-file" in argv:
        with open(argv[argv.index("--config-file") + 1], encoding="utf-8") as handle:
            config_text = handle.read()
    with open(log, "a", encoding="utf-8") as handle:
        handle.write("CONFIG " + config_text.replace("\\n", "|") + "\\n")

mode = os.environ.get("FAKE_TIDY_MODE", "clean")
diag_path = os.environ.get("FAKE_TIDY_DIAG_PATH", source)
diag_line = os.environ.get("FAKE_TIDY_DIAG_LINE", "3")
if mode == "diagnostic":
    print(f"{diag_path}:{diag_line}:5: warning: member assignment in constructor [cppcoreguidelines-prefer-member-initializer]")
    print(f"    {diag_line} |     x_ = x;")
    print("      |     ^")
    sys.exit(1)
if mode == "foreign":
    print("/usr/include/third_party.h:12:3: warning: bad system code [cppcoreguidelines-pro-type-reinterpret-cast]")
    print("   12 | call();")
    print("      | ^~~~")
    sys.exit(1)
if mode == "tool-error":
    print(f"Error while processing {source}.")
    sys.exit(1)
sys.exit(0)
"""


class ParityScriptTest(unittest.TestCase):
    def setUp(self):
        self.parity = load_module("parity_script", PARITY)
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self.fake = self.root / "fake-clang-tidy"
        self.fake.write_text(FAKE_TIDY, encoding="utf-8")
        self.fake.chmod(self.fake.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
        self.db_dir = self.root / "build"
        self.db_dir.mkdir()
        self.git("init", "-q")
        self.git("config", "user.email", "parity@test")
        self.git("config", "user.name", "parity")
        self.git("config", "commit.gpgsign", "false")

    def tearDown(self):
        self.tmp.cleanup()

    def git(self, *args):
        result = subprocess.run(
            ["git", *args], cwd=self.root, capture_output=True, text=True, check=False
        )
        self.assertEqual(result.returncode, 0, f"git {args}: {result.stderr}")
        return result.stdout.strip()

    def write(self, rel, text):
        path = self.root / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")
        return path

    def add_db_entries(self, *rels):
        database = self.db_dir / "compile_commands.json"
        entries = json.loads(database.read_text()) if database.exists() else []
        for rel in rels:
            entries.append(
                {
                    "directory": str(self.db_dir),
                    "command": f"/usr/bin/clang++ -c {self.root / rel}",
                    "file": str(self.root / rel),
                }
            )
        database.write_text(json.dumps(entries), encoding="utf-8")

    def commit_all(self):
        self.git("add", "-A")
        self.git("commit", "-qm", "init")
        return self.git("rev-parse", "HEAD")

    def run_checker(self, mode="clean", base=None, diag_line=None, diag_path=None):
        log = self.root / "invocations.log"
        env = os.environ.copy()
        env["FAKE_TIDY_LOG"] = str(log)
        env["FAKE_TIDY_MODE"] = mode
        if diag_line is not None:
            env["FAKE_TIDY_DIAG_LINE"] = str(diag_line)
        if diag_path is not None:
            env["FAKE_TIDY_DIAG_PATH"] = str(diag_path)
        command = [
            sys.executable,
            str(PARITY),
            "--repo-root",
            str(self.root),
            "--build-dir",
            str(self.db_dir),
            "--clang-tidy",
            str(self.fake),
            "--base",
            base or self.git("rev-parse", "HEAD"),
        ]
        result = subprocess.run(command, capture_output=True, text=True, env=env, check=False)
        lines = log.read_text(encoding="utf-8").splitlines() if log.exists() else []
        return result, lines

    # -- diff parsing -------------------------------------------------------

    def test_parse_diff_ranges_extracts_new_side_hunks(self):
        diff = (
            "diff --git a/ogreqml/src/A.cpp b/ogreqml/src/A.cpp\n"
            "--- a/ogreqml/src/A.cpp\n"
            "+++ b/ogreqml/src/A.cpp\n"
            "@@ -1,2 +10,3 @@\n"
            "+added\n"
            "@@ -5 +20,1 @@\n"
            "+added\n"
            "diff --git a/demo/Main.cpp b/demo/Main.cpp\n"
            "--- a/demo/Main.cpp\n"
            "+++ b/demo/Main.cpp\n"
            "@@ -7 +9,2 @@\n"
            "+added\n"
        )
        ranges = self.parity.parse_diff_ranges(diff)
        self.assertEqual(ranges["ogreqml/src/A.cpp"], [(10, 12), (20, 20)])
        self.assertEqual(ranges["demo/Main.cpp"], [(9, 10)])

    def test_parse_diff_ranges_skips_deleted_files_and_pure_deletions(self):
        diff = (
            "diff --git a/ogreqml/src/Gone.cpp b/ogreqml/src/Gone.cpp\n"
            "--- a/ogreqml/src/Gone.cpp\n"
            "+++ /dev/null\n"
            "@@ -1,3 +0,0 @@\n"
            "-removed\n"
            "diff --git a/ogreqml/src/Cut.cpp b/ogreqml/src/Cut.cpp\n"
            "--- a/ogreqml/src/Cut.cpp\n"
            "+++ b/ogreqml/src/Cut.cpp\n"
            "@@ -4,2 +4,0 @@\n"
            "-removed\n"
        )
        ranges = self.parity.parse_diff_ranges(diff)
        self.assertNotIn("ogreqml/src/Gone.cpp", ranges)
        self.assertNotIn("ogreqml/src/Cut.cpp", ranges)

    def test_parse_diff_ranges_handles_new_files(self):
        diff = (
            "diff --git a/tests/test_new.cpp b/tests/test_new.cpp\n"
            "new file mode 100644\n"
            "--- /dev/null\n"
            "+++ b/tests/test_new.cpp\n"
            "@@ -0,0 +1,5 @@\n"
            "+five\n"
        )
        ranges = self.parity.parse_diff_ranges(diff)
        self.assertEqual(ranges["tests/test_new.cpp"], [(1, 5)])

    def test_parse_diff_ranges_decodes_git_c_quoted_paths_as_bytes(self):
        # Git quotes non-ASCII paths as C-style escapes of the UTF-8 bytes
        # (`Caf\303\251.cpp`); decoding them as bytes and then with the
        # filesystem encoding must yield the path the compile database carries.
        diff = (
            'diff --git "a/ogreqml/src/Caf\\303\\251.cpp" "b/ogreqml/src/Caf\\303\\251.cpp"\n'
            "new file mode 100644\n"
            "--- /dev/null\n"
            '+++ "b/ogreqml/src/Caf\\303\\251.cpp"\n'
            "@@ -0,0 +1,2 @@\n"
            "+int a() { return 0; }\n"
            "+int b() { return 0; }\n"
        )
        ranges = self.parity.parse_diff_ranges(diff)
        self.assertEqual(ranges, {"ogreqml/src/Café.cpp": [(1, 2)]})

    def test_parse_diff_ranges_decodes_git_control_escapes(self):
        diff = (
            'diff --git "a/ogreqml/src/tab\\there.cpp" "b/ogreqml/src/tab\\there.cpp"\n'
            '--- "a/ogreqml/src/tab\\there.cpp"\n'
            '+++ "b/ogreqml/src/tab\\there.cpp"\n'
            "@@ -0,0 +1,1 @@\n"
            "+int a() { return 0; }\n"
        )
        ranges = self.parity.parse_diff_ranges(diff)
        self.assertEqual(ranges, {"ogreqml/src/tab\there.cpp": [(1, 1)]})

    def test_parse_diff_ranges_keeps_hunk_lines_that_start_like_file_headers(self):
        # An added line `++ counter;` renders as `+++ counter;` in the patch;
        # it must not be mistaken for the next file's new-side header, or the
        # later hunks of A.cpp would be attributed to `counter;`.
        diff = (
            "diff --git a/ogreqml/src/A.cpp b/ogreqml/src/A.cpp\n"
            "--- a/ogreqml/src/A.cpp\n"
            "+++ b/ogreqml/src/A.cpp\n"
            "@@ -2,0 +3,1 @@\n"
            "+++ counter;\n"
            "@@ -6,1 +7,1 @@\n"
            "-int old = 0;\n"
            "+++ counter;\n"
            "@@ -10,0 +11,1 @@\n"
            "+int x = 0;\n"
        )
        ranges = self.parity.parse_diff_ranges(diff)
        self.assertEqual(ranges, {"ogreqml/src/A.cpp": [(3, 3), (7, 7), (11, 11)]})

    # -- base-ref sanitization (pythonsecurity:S8705 argument-injection shape) --

    def test_sanitize_base_ref_returns_the_ref_shaped_value(self):
        # The value handed to git must be the sanitizer's return value: a
        # fresh string constrained by SAFE_BASE_REF. Measured on head
        # 44ecfbe: validating the original argparse value in place (void
        # validator + early return) left S8705 flagging the flow.
        for ref in (
            "origin/main",
            "main",
            "HEAD",
            "v1.2.3",
            "feature/x",
            "a-b_c.d",
            "a1b2c3d4e5f6g7h8i9j0k1l2m3n4o5p6q7r8s9t0",
        ):
            self.assertEqual(self.parity.sanitize_base_ref(ref), ref)

    def test_sanitize_base_ref_rejects_injection_shapes(self):
        for ref in (
            "-upload-pack=evil",
            "--help",
            "-c",
            "foo bar",
            "a;rm -rf /",
            "$(id)",
            "a|b",
            "",
        ):
            with self.subTest(ref=ref):
                with self.assertRaises(ValueError) as caught:
                    self.parity.sanitize_base_ref(ref)
                self.assertIn("--base", str(caught.exception))

    def test_malicious_base_ref_never_reaches_clang_tidy(self):
        self.write("ogreqml/src/A.cpp", "int a() { return 0; }\n")
        self.add_db_entries("ogreqml/src/A.cpp")
        base = self.commit_all()
        self.write("ogreqml/src/A.cpp", "int a() { return 1; }\n")
        # A value that is not ref-shaped (here: contains a space) must be
        # rejected by the script itself, before any git or clang-tidy call.
        result, lines = self.run_checker(base="foo bar")
        self.assertEqual(result.returncode, 2, result.stdout + result.stderr)
        self.assertIn("--base", result.stderr)
        self.assertEqual([line for line in lines if line.startswith("INVOKED ")], [])
        # A leading-dash value never reaches the script's value slot at all
        # (argparse refuses it as a missing argument); the run must still end
        # non-zero without a single clang-tidy invocation.
        result, lines = self.run_checker(base="-upload-pack=evil")
        self.assertEqual(result.returncode, 2, result.stdout + result.stderr)
        self.assertEqual([line for line in lines if line.startswith("INVOKED ")], [])

    # -- driver seam ----------------------------------------------------------

    def test_set_first_party_roots_seam_widens_scope_to_tests(self):
        driver = load_module("driver_script", DRIVER)
        repo_root = str(self.root)
        tests_path = str(self.root / "tests" / "Test.cpp")
        shim_path = str(self.root / "ogreqml" / "src" / "vulkan-shim" / "volk.h")
        default = driver.FIRST_PARTY_ROOTS
        try:
            self.assertFalse(driver.is_first_party_file(tests_path, repo_root))
            driver.set_first_party_roots(("ogreqml/", "demo/", "tests/"))
            self.assertTrue(driver.is_first_party_file(tests_path, repo_root))
            self.assertFalse(driver.is_first_party_file(shim_path, repo_root))
        finally:
            driver.set_first_party_roots(default)
        self.assertFalse(driver.is_first_party_file(tests_path, repo_root))

    # -- end-to-end with a throwaway git repo and fake clang-tidy ------------

    def test_clean_run_analyzes_only_changed_first_party_sources(self):
        self.write("ogreqml/src/A.cpp", "int a() { return 0; }\n")
        self.write("ogreqml/src/B.cpp", "int b() { return 0; }\n")
        self.write("README.md", "docs\n")
        self.add_db_entries("ogreqml/src/A.cpp", "ogreqml/src/B.cpp")
        base = self.commit_all()
        self.write("ogreqml/src/A.cpp", "int a() { return 1; }\nint a2() { return 2; }\n")
        result, lines = self.run_checker(base=base)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        invoked = [line for line in lines if line.startswith("INVOKED ")]
        self.assertEqual(invoked, [f"INVOKED {self.root / 'ogreqml' / 'src' / 'A.cpp'}"])
        self.assertIn("clean", result.stdout)

    def test_diagnostic_on_a_changed_line_is_kept(self):
        self.write(
            "ogreqml/src/A.cpp",
            "int a() { return 0; }\nint a2() { return 0; }\nint a3() { return 0; }\n",
        )
        self.add_db_entries("ogreqml/src/A.cpp")
        base = self.commit_all()
        # Line 2 is modified and line 4 appended with line 3 as unchanged
        # separator: git emits hunks (2, 2) and (4, 4).
        self.write(
            "ogreqml/src/A.cpp",
            "int a() { return 0; }\n"
            "int a2() { return 42; }\n"
            "int a3() { return 0; }\n"
            "int a4() { return 3; }\n",
        )
        for line in (2, 4):
            result, _ = self.run_checker(mode="diagnostic", base=base, diag_line=line)
            self.assertNotEqual(result.returncode, 0, f"line {line}: {result.stdout}")
            self.assertIn("cppcoreguidelines-prefer-member-initializer", result.stdout)

    def test_diagnostic_on_an_unchanged_line_is_dropped(self):
        self.write(
            "ogreqml/src/A.cpp",
            "int a() { return 0; }\nint a2() { return 0; }\nint a3() { return 0; }\n",
        )
        self.add_db_entries("ogreqml/src/A.cpp")
        base = self.commit_all()
        self.write(
            "ogreqml/src/A.cpp",
            "int a() { return 0; }\n"
            "int a2() { return 42; }\n"
            "int a3() { return 0; }\n"
            "int a4() { return 3; }\n",
        )
        # Lines 1 and 3 are unchanged context; clang-tidy's own --line-filter
        # would match them lexically, but the gate filters on normpath-resolved
        # ranges, so these diagnostics must not fail the run.
        for line in (1, 3):
            result, _ = self.run_checker(mode="diagnostic", base=base, diag_line=line)
            self.assertEqual(result.returncode, 0, f"line {line}: {result.stdout + result.stderr}")
            self.assertNotIn("prefer-member-initializer", result.stdout)

    def test_header_diagnostic_lines_are_gated_like_source_lines(self):
        self.write(
            "ogreqml/src/H.h",
            "#pragma once\ninline int h() { return 0; }\ninline int h_old() { return 1; }\n",
        )
        self.write("ogreqml/src/User.cpp", '#include "H.h"\nint u() { return h() + h_old(); }\n')
        self.add_db_entries("ogreqml/src/User.cpp")
        base = self.commit_all()
        # Change line 2 and append: changed ranges (2, 2) and (4, 4); lines 1
        # and 3 are unchanged. The diagnostic path is the header itself, the
        # TU that includes it is still the one clang-tidy analyzes.
        self.write(
            "ogreqml/src/H.h",
            "#pragma once\n"
            "inline int h() { return 42; }\n"
            "inline int h_old() { return 1; }\n"
            "inline int h_new() { return 2; }\n",
        )
        header = self.root / "ogreqml" / "src" / "H.h"
        for line in (2, 4):
            result, _ = self.run_checker(
                mode="diagnostic", base=base, diag_line=line, diag_path=header
            )
            self.assertNotEqual(result.returncode, 0, f"line {line}: {result.stdout}")
        for line in (1, 3):
            result, _ = self.run_checker(
                mode="diagnostic", base=base, diag_line=line, diag_path=header
            )
            self.assertEqual(result.returncode, 0, f"line {line}: {result.stdout + result.stderr}")

    def test_transitively_included_header_is_analyzed(self):
        self.write("ogreqml/src/H.h", "#pragma once\ninline int h() { return 0; }\n")
        self.write("ogreqml/src/W.h", '#pragma once\n#include "H.h"\n')
        self.write("ogreqml/src/User.cpp", '#include "W.h"\nint u() { return h(); }\n')
        self.add_db_entries("ogreqml/src/User.cpp")
        base = self.commit_all()
        # Only the header reached through the wrapper changes; mapping just
        # the source's direct includes would skip the whole clang-tidy pass.
        self.write("ogreqml/src/H.h", "#pragma once\ninline int h() { return 42; }\n")
        header = self.root / "ogreqml" / "src" / "H.h"
        result, lines = self.run_checker(
            mode="diagnostic", base=base, diag_line=2, diag_path=str(header)
        )
        self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("prefer-member-initializer", result.stdout)
        self.assertNotIn("no compile-database translation unit includes it", result.stderr)
        invoked = [line for line in lines if line.startswith("INVOKED ")]
        self.assertEqual(
            invoked, [f"INVOKED {self.root / 'ogreqml' / 'src' / 'User.cpp'}"]
        )

    def test_fails_on_a_first_party_diagnostic(self):
        self.write("ogreqml/src/A.cpp", "int a() { return 0; }\n")
        self.add_db_entries("ogreqml/src/A.cpp")
        base = self.commit_all()
        self.write("ogreqml/src/A.cpp", "int a() { return 1; }\n")
        result, _ = self.run_checker(mode="diagnostic", base=base, diag_line=1)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("cppcoreguidelines-prefer-member-initializer", result.stdout)

    def test_non_ascii_changed_source_is_analyzed_end_to_end(self):
        rel = "ogreqml/src/Café.cpp"
        self.write(rel, "int a() { return 0; }\n")
        self.add_db_entries(rel)
        base = self.commit_all()
        self.write(rel, "int a() { return 1; }\n")
        result, lines = self.run_checker(mode="diagnostic", base=base, diag_line=1)
        invoked = [line for line in lines if line.startswith("INVOKED ")]
        self.assertEqual(
            invoked,
            [f"INVOKED {self.root / 'ogreqml' / 'src' / 'Café.cpp'}"],
            result.stdout + result.stderr,
        )
        self.assertNotEqual(result.returncode, 0)

    def test_hunk_content_that_looks_like_a_header_keeps_later_hunks_gated(self):
        self.write("ogreqml/src/A.cpp", "int a() { return 0; }\nint b() { return 0; }\n")
        self.add_db_entries("ogreqml/src/A.cpp")
        base = self.commit_all()
        self.write(
            "ogreqml/src/A.cpp",
            "int a() { return 0; }\n"
            "++ counter;\n"
            "int b() { return 0; }\n"
            "int c() { return 0; }\n",
        )
        result, _ = self.run_checker(mode="diagnostic", base=base, diag_line=4)
        self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("prefer-member-initializer", result.stdout)

    def test_user_diff_prefix_config_cannot_hide_changed_files(self):
        self.write("ogreqml/src/A.cpp", "int a() { return 0; }\n")
        self.add_db_entries("ogreqml/src/A.cpp")
        base = self.commit_all()
        self.write("ogreqml/src/A.cpp", "int a() { return 1; }\n")
        for key, value in (("diff.mnemonicPrefix", "true"), ("diff.noprefix", "true")):
            with self.subTest(config=key):
                self.git("config", key, value)
                (self.root / "invocations.log").unlink(missing_ok=True)
                try:
                    result, lines = self.run_checker(mode="diagnostic", base=base, diag_line=1)
                finally:
                    self.git("config", "--unset", key)
                self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
                invoked = [line for line in lines if line.startswith("INVOKED ")]
                self.assertEqual(
                    invoked, [f"INVOKED {self.root / 'ogreqml' / 'src' / 'A.cpp'}"]
                )

    def test_user_inter_hunk_context_cannot_widen_changed_ranges(self):
        # diff.interHunkContext merges nearby hunks even with --unified=0
        # (measured: changed lines 1 and 5 yield one `+1,5` hunk with
        # interHunkContext=4), which would mark unchanged line 3 as changed.
        self.write(
            "ogreqml/src/A.cpp",
            "int a = 0;\nint b = 0;\nint c = 0;\nint d = 0;\nint e = 0;\n",
        )
        self.add_db_entries("ogreqml/src/A.cpp")
        base = self.commit_all()
        self.write(
            "ogreqml/src/A.cpp",
            "int a = 1;\nint b = 0;\nint c = 0;\nint d = 0;\nint e = 1;\n",
        )
        self.git("config", "diff.interHunkContext", "4")
        try:
            result, _ = self.run_checker(mode="diagnostic", base=base, diag_line=3)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertNotIn("prefer-member-initializer", result.stdout)
            (self.root / "invocations.log").unlink(missing_ok=True)
            changed, _ = self.run_checker(mode="diagnostic", base=base, diag_line=1)
            self.assertNotEqual(changed.returncode, 0, changed.stdout + changed.stderr)
            self.assertIn("prefer-member-initializer", changed.stdout)
        finally:
            self.git("config", "--unset", "diff.interHunkContext")

    def test_drops_third_party_diagnostics(self):
        self.write("ogreqml/src/A.cpp", "int a() { return 0; }\n")
        self.add_db_entries("ogreqml/src/A.cpp")
        base = self.commit_all()
        self.write("ogreqml/src/A.cpp", "int a() { return 1; }\n")
        result, _ = self.run_checker(mode="foreign", base=base)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertNotIn("third_party.h", result.stdout)

    def test_fails_on_a_clang_tidy_tool_error(self):
        self.write("ogreqml/src/A.cpp", "int a() { return 0; }\n")
        self.add_db_entries("ogreqml/src/A.cpp")
        base = self.commit_all()
        self.write("ogreqml/src/A.cpp", "int a() { return 1; }\n")
        result, _ = self.run_checker(mode="tool-error", base=base)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("Error while processing", result.stderr)

    def test_header_change_analyzes_the_including_translation_unit(self):
        self.write("ogreqml/src/H.h", "#pragma once\ninline int h() { return 0; }\n")
        self.write("ogreqml/src/User.cpp", '#include "H.h"\nint u() { return h(); }\n')
        self.add_db_entries("ogreqml/src/User.cpp")
        base = self.commit_all()
        self.write(
            "ogreqml/src/H.h",
            "#pragma once\ninline int h() { return 0; }\ninline int h2() { return 2; }\n",
        )
        result, lines = self.run_checker(base=base)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        invoked = [line for line in lines if line.startswith("INVOKED ")]
        self.assertEqual(invoked, [f"INVOKED {self.root / 'ogreqml' / 'src' / 'User.cpp'}"])

    def test_changed_header_without_including_tu_warns(self):
        self.write("ogreqml/src/Lonely.h", "#pragma once\nint lonely();\n")
        self.add_db_entries()
        base = self.commit_all()
        self.write("ogreqml/src/Lonely.h", "#pragma once\nint lonely();\nint lonely2();\n")
        result, lines = self.run_checker(base=base)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual([line for line in lines if line.startswith("INVOKED ")], [])
        self.assertIn("Lonely.h", result.stderr)

    def test_changed_source_without_database_entry_warns(self):
        self.write("ogreqml/src/A.cpp", "int a() { return 0; }\n")
        self.add_db_entries()
        base = self.commit_all()
        self.write("ogreqml/src/A.cpp", "int a() { return 1; }\n")
        result, lines = self.run_checker(base=base)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual([line for line in lines if line.startswith("INVOKED ")], [])
        self.assertIn("A.cpp", result.stderr)

    def test_generated_config_text_is_pinned(self):
        # Pins the exact generated config so refactors of generate_tidy_config
        # (e.g. append -> extend) cannot drift the check selection silently.
        self.assertEqual(
            self.parity.generate_tidy_config(),
            "Checks: >\n"
            "  -*,\n"
            "  cppcoreguidelines-prefer-member-initializer,\n"
            "  cppcoreguidelines-pro-type-reinterpret-cast,\n"
            "  readability-function-cognitive-complexity\n"
            "CheckOptions:\n"
            "  - key: readability-function-cognitive-complexity.Threshold\n"
            "    value: 25\n"
            "HeaderFilterRegex: '(^|/)(ogreqml|demo|tests)/'\n"
            "ExcludeHeaderFilterRegex: '(^|/)vulkan-shim/'\n"
            "WarningsAsErrors: ''\n",
        )

    def test_generated_config_enables_only_the_existing_parity_checks(self):
        self.write("ogreqml/src/A.cpp", "int a() { return 0; }\n")
        self.add_db_entries("ogreqml/src/A.cpp")
        base = self.commit_all()
        self.write("ogreqml/src/A.cpp", "int a() { return 1; }\n")
        result, lines = self.run_checker(base=base)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        config = next(line for line in lines if line.startswith("CONFIG "))[len("CONFIG ") :]
        for expected in (
            "cppcoreguidelines-prefer-member-initializer",
            "cppcoreguidelines-pro-type-reinterpret-cast",
            "readability-function-cognitive-complexity",
            "readability-function-cognitive-complexity.Threshold",
        ):
            self.assertIn(expected, config)
        # No custom check logic: the gate must not write its own checks.
        self.assertNotIn("CustomChecks", config)
        self.assertNotIn("ExperimentalCustomChecks", config)
        self.assertNotIn("lambdaExpr", config)

    def test_no_changes_exits_clean_without_invocations(self):
        self.write("ogreqml/src/A.cpp", "int a() { return 0; }\n")
        self.add_db_entries("ogreqml/src/A.cpp")
        base = self.commit_all()
        result, lines = self.run_checker(base=base)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual([line for line in lines if line.startswith("INVOKED ")], [])

    def test_non_first_party_changes_are_ignored(self):
        self.write("docs/notes.md", "notes\n")
        base = self.commit_all()
        self.write("docs/notes.md", "notes updated\n")
        result, lines = self.run_checker(base=base)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual([line for line in lines if line.startswith("INVOKED ")], [])

    def test_rejects_a_non_clang_compilation_database(self):
        self.write("ogreqml/src/A.cpp", "int a() { return 0; }\n")
        self.add_db_entries("ogreqml/src/A.cpp")
        entries = json.loads((self.db_dir / "compile_commands.json").read_text())
        entries[0]["command"] = entries[0]["command"].replace("/usr/bin/clang++", "/usr/bin/g++")
        (self.db_dir / "compile_commands.json").write_text(json.dumps(entries), encoding="utf-8")
        base = self.commit_all()
        self.write("ogreqml/src/A.cpp", "int a() { return 1; }\n")
        result, lines = self.run_checker(base=base)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("clang", result.stderr.lower())
        self.assertEqual([line for line in lines if line.startswith("INVOKED ")], [])

    def test_unknown_base_ref_fails_with_a_clear_error(self):
        self.write("ogreqml/src/A.cpp", "int a() { return 0; }\n")
        self.add_db_entries("ogreqml/src/A.cpp")
        self.commit_all()
        result, _ = self.run_checker(base="no-such-ref-exists")
        self.assertEqual(result.returncode, 2)
        self.assertIn("no-such-ref-exists", result.stderr)


if __name__ == "__main__":
    unittest.main()