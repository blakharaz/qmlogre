#!/usr/bin/env python3
"""Tests for scripts/check-safe-cxx.py (issue #106).

The Safe C++ CI gate is a thin driver around a pinned `safec++` check-only run
over explicitly named first-party headers. These tests pin the driver's behaviour
with a fake compiler so they need no Safe C++ toolchain, Qt, Ogre or display.
"""

import hashlib
import importlib.util
import io
import os
import shutil
import stat
import subprocess
import sys
import tarfile
import tempfile
import unittest
from pathlib import Path
from unittest import mock

REPO_ROOT = Path(__file__).resolve().parent.parent
SCRIPT = REPO_ROOT / "scripts" / "check-safe-cxx.py"
# Loading the driver as a module for unit tests must not leave __pycache__ in the
# working tree (ctest runs this suite on every build leg).
sys.dont_write_bytecode = True

spec = importlib.util.spec_from_file_location("check_safe_cxx", SCRIPT)
check_safe_cxx = importlib.util.module_from_spec(spec)
spec.loader.exec_module(check_safe_cxx)

FAKE_SAFECXX = """#!/usr/bin/env python3
import os
import sys

if "--version" in sys.argv:
    print(os.environ.get("FAKE_SAFECXX_VERSION", "Safe C 0.5.32 clang version 24.0.0git"))
    sys.exit(0)

mode = os.environ.get("FAKE_SAFECXX_MODE", "clean")
if mode == "clean":
    sys.exit(0)
# The driver checks each header in its own stdin TU; the error modes report a
# diagnostic for RenderTargetRules.h and stay clean for the other checked files.
tu = sys.stdin.read()
if mode in ("errors", "fatal") and "RenderTargetRules.h" not in tu:
    sys.exit(0)
if mode == "errors":
    print("ogreqml/src/RenderTargetRules.h:42:9: error: pointer arithmetic is not allowed [SCX0055]")
    print("   42 |         p += 4;")
    print("      |         ^~~~~")
    print("ogreqml/src/RenderTargetRules.h:42:9: note: use std::span, a container or an index")
    print("1 warning and 1 error generated.")
    sys.exit(1)
if mode == "fatal":
    print("ogreqml/src/RenderTargetRules.h:2:10: fatal error: 'Missing.h' file not found")
    print("1 error generated.")
    sys.exit(1)
if mode == "tool-failure":
    print("safec++: error: unable to find resource dir")
    sys.exit(2)
if mode == "uses-stdin":
    with open(os.environ["FAKE_SAFECXX_TU_LOG"], "a", encoding="utf-8") as handle:
        handle.write(tu)
    sys.exit(0)
sys.exit(3)
"""


class SafeCxxCheckTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.tmp_root = Path(self.tmp.name)
        self.fake_bin = self.tmp_root / "bin" / "safec++"
        self.fake_bin.parent.mkdir(parents=True)
        self.fake_bin.write_text(FAKE_SAFECXX, encoding="utf-8")
        self.fake_bin.chmod(self.fake_bin.stat().st_mode | stat.S_IXUSR)

    def run_driver(self, *args, env=None):
        full_env = os.environ.copy()
        full_env["SAFECXX"] = str(self.fake_bin)
        if env:
            full_env.update(env)
        return subprocess.run(
            [sys.executable, str(SCRIPT), *args],
            cwd=REPO_ROOT,
            env=full_env,
            capture_output=True,
            text=True,
            check=False,
        )

    def test_checked_files_are_explicit_first_party_qt_ogre_free_headers(self):
        self.assertEqual(
            check_safe_cxx.CHECKED_FILES,
            (
                "ogreqml/src/RenderTargetRules.h",
                "ogreqml/src/PixelLayout.h",
                "ogreqml/src/FusedReadback.h",
                "ogreqml/src/ThreadedHandover.h",
            ),
        )
        for rel in check_safe_cxx.CHECKED_FILES:
            path = REPO_ROOT / rel
            self.assertTrue(path.is_file(), rel)
            self.assertTrue(rel.startswith("ogreqml/src/"), rel)
            text = path.read_text(encoding="utf-8")
            self.assertNotIn("#include <Q", text)
            self.assertNotIn("#include <Ogre", text)
            self.assertFalse(check_safe_cxx.contains_unsafe(text))

    def test_command_uses_pinned_check_only_flags(self):
        # The command does not depend on which header is checked (the TU comes
        # in on stdin), so build_command takes no file argument (Sonar S1172).
        cmd = check_safe_cxx.build_command(str(self.fake_bin), REPO_ROOT)
        self.assertEqual(cmd[0], str(self.fake_bin))
        for flag in ("-fsafe-cxx", "-fsyntax-only", "-fsafe-c-bounds=proven", "-std=c++20", "-ferror-limit=0"):
            self.assertIn(flag, cmd)
        self.assertEqual(cmd[-3:], ["-x", "c++", "-"])
        self.assertEqual(check_safe_cxx.tu_for(check_safe_cxx.CHECKED_FILES[0]), '#include "RenderTargetRules.h"\n')

    def test_parse_diagnostics_counts_errors_and_codes(self):
        output = (
            "a.h:1:2: warning: unused variable [-Wunused-variable]\n"
            "a.h:3:4: error: pointer arithmetic [SCX0055]\n"
            "    3 |   p += 1;\n"
            "a.h:3:4: note: use std::span\n"
            "b.h:4:10: fatal error: 'Missing.h' file not found\n"
            "1 warning and 2 errors generated.\n"
        )
        diags = check_safe_cxx.parse_diagnostics(output)
        self.assertEqual(len(diags), 3)
        self.assertEqual(diags[0]["severity"], "warning")
        self.assertEqual(diags[1]["severity"], "error")
        self.assertEqual(diags[1]["code"], "SCX0055")
        self.assertEqual(diags[2]["severity"], "error")
        self.assertEqual(check_safe_cxx.error_count(diags), 2)
        self.assertEqual(check_safe_cxx.warning_count(diags), 1)

    def test_comments_and_literals_do_not_count_as_unsafe_escape_hatches(self):
        self.assertFalse(check_safe_cxx.contains_unsafe("// __unsafe is not allowed here\n"))
        self.assertFalse(check_safe_cxx.contains_unsafe("/* __unsafe */ int x = 0;\n"))
        self.assertFalse(check_safe_cxx.contains_unsafe('const char* msg = "__unsafe";\n'))
        # C++ digit separators must not be mistaken for character literals.
        self.assertFalse(
            check_safe_cxx.contains_unsafe(
                "constexpr int a = 1'000;\n// Never use __unsafe in this file.\nconstexpr int b = 2'000;\n"
            )
        )
        self.assertFalse(check_safe_cxx.contains_unsafe("char c = '\\'';\n"))
        # An escaped quote does not end a string literal early.
        self.assertFalse(check_safe_cxx.contains_unsafe('const char* s = "a\\"__unsafe\\"b";\n'))
        self.assertTrue(check_safe_cxx.contains_unsafe('const char* s = "a\\"b";\n__unsafe int f() { return 0; }\n'))
        self.assertTrue(check_safe_cxx.contains_unsafe("__unsafe int f() { return 0; }\n"))
        self.assertTrue(check_safe_cxx.contains_unsafe("int x = 1'000;\n__unsafe int f() { return 0; }\n"))

    def test_hexadecimal_digit_separators_do_not_hide_escape_hatches(self):
        self.assertTrue(
            check_safe_cxx.contains_unsafe("constexpr auto mask = 0xAB'CD;\n__unsafe int f() { return 0; }\n")
        )
        self.assertFalse(check_safe_cxx.contains_unsafe("constexpr auto mask = 0xAB'CD;\n"))

    def test_raw_strings_are_consumed_through_their_delimiter(self):
        # A quote inside a raw string must not end the literal early and hide a
        # later escape hatch; __unsafe inside a raw string is not code.
        self.assertTrue(
            check_safe_cxx.contains_unsafe('constexpr auto text = R"(a"b)";\n__unsafe int f() { return 0; }\n')
        )
        self.assertTrue(
            check_safe_cxx.contains_unsafe('constexpr auto text = R"tag(a"b)tag";\n__unsafe int f() { return 0; }\n')
        )
        self.assertFalse(check_safe_cxx.contains_unsafe('constexpr auto text = R"(__unsafe)";\n'))

    def test_backslash_newline_splicing_runs_before_tokenization(self):
        # The preprocessor joins __un\ + newline + safe into __unsafe.
        self.assertTrue(check_safe_cxx.contains_unsafe("__un\\\nsafe int f() { return 0; }\n"))
        # A line comment continued across a splice stays a comment.
        self.assertFalse(check_safe_cxx.contains_unsafe("// note \\\n__unsafe int f() { return 0; }\n"))

    def test_clean_fake_compiler_passes(self):
        result = self.run_driver()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn(check_safe_cxx.CHECKED_FILES[0], result.stdout)
        self.assertIn("-fsafe-c-bounds=proven", result.stdout)
        self.assertIn("checked files: 4", result.stdout)
        for rel in check_safe_cxx.CHECKED_FILES:
            self.assertIn(f"CHECK {rel}", result.stdout)
        self.assertIn("summary: 4 checked file(s), 0 error(s), 0 warning(s)", result.stdout)
        self.assertIn("Safe C++ check PASSED", result.stdout)

    def test_error_diagnostics_fail_with_count(self):
        result = self.run_driver(env={"FAKE_SAFECXX_MODE": "errors"})
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("SCX0055", result.stdout + result.stderr)
        self.assertIn("1 error(s)", result.stdout + result.stderr)

    def test_fatal_diagnostic_is_counted_as_an_error(self):
        result = self.run_driver(env={"FAKE_SAFECXX_MODE": "fatal"})
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("1 error(s)", result.stdout + result.stderr)
        self.assertNotIn("tool error", result.stdout + result.stderr)
        self.assertIn("'Missing.h' file not found", result.stdout + result.stderr)

    def test_tool_failure_without_diagnostics_fails_closed(self):
        result = self.run_driver(env={"FAKE_SAFECXX_MODE": "tool-failure"})
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("tool error", result.stdout + result.stderr)

    def test_wrong_toolchain_version_is_rejected(self):
        result = self.run_driver(env={"FAKE_SAFECXX_VERSION": "Safe C 0.5.31 clang version 24.0.0git"})
        self.assertNotEqual(result.returncode, 0)
        self.assertIn(check_safe_cxx.EXPECTED_VERSION, result.stdout + result.stderr)

    def test_version_prefix_with_extra_digits_is_rejected(self):
        result = self.run_driver(env={"FAKE_SAFECXX_VERSION": "Safe C 0.5.320 clang version 24.0.0git"})
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("not the pinned Safe C++ release", result.stdout + result.stderr)

    def test_unsafe_in_checked_header_is_rejected(self):
        repo = self.tmp_root / "repo"
        (repo / "ogreqml" / "src").mkdir(parents=True)
        for rel in check_safe_cxx.CHECKED_FILES:
            shutil.copy(REPO_ROOT / rel, repo / rel)
        unsafe = repo / check_safe_cxx.CHECKED_FILES[-1]
        escape = "\n__unsafe int escape() { return 0; }\n"
        unsafe.write_text(unsafe.read_text(encoding="utf-8") + escape, encoding="utf-8")
        result = self.run_driver("--repo-root", str(repo))
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("__unsafe", result.stdout + result.stderr)
        self.assertIn(f"FAIL {check_safe_cxx.CHECKED_FILES[-1]}: __unsafe", result.stdout + result.stderr)

    def test_check_receives_single_header_translation_unit(self):
        log = self.tmp_root / "tu.log"
        result = self.run_driver(env={"FAKE_SAFECXX_MODE": "uses-stdin", "FAKE_SAFECXX_TU_LOG": str(log)})
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        expected = "".join(f'#include "{Path(rel).name}"\n' for rel in check_safe_cxx.CHECKED_FILES)
        self.assertEqual(log.read_text(encoding="utf-8"), expected)

    def test_release_pin_and_checksums(self):
        self.assertEqual(check_safe_cxx.RELEASE_TAG, "safe-c-v0.5.32")
        self.assertEqual(len(check_safe_cxx.TARBALL_SHA256), 64)
        self.assertEqual(len(check_safe_cxx.STD_HEADERS_SHA256), 64)
        self.assertEqual(check_safe_cxx.EXPECTED_VERSION, "0.5.32")
        self.assertTrue(check_safe_cxx.ASSET_URL.endswith("/safe-c-v0.5.32/"))

    def test_install_toolchain_verifies_checksums_and_unpacks(self):
        assets = self.tmp_root / "assets"
        assets.mkdir()
        fake_compiler = self.tmp_root / "fake-safec++"
        fake_compiler.write_text(
            "#!/bin/sh\nprintf 'Safe C 0.5.32 clang version 24.0.0git\\n'\n", encoding="utf-8"
        )
        fake_compiler.chmod(0o755)
        for name in (check_safe_cxx.TARBALL_NAME, check_safe_cxx.STD_HEADERS_NAME):
            data = io.BytesIO()
            with tarfile.open(fileobj=data, mode="w:gz") as tar:
                info = tarfile.TarInfo(f"{check_safe_cxx.TOOLCHAIN_SUBDIR}/bin/safec++")
                info.mode = 0o755
                content = fake_compiler.read_bytes()
                info.size = len(content)
                tar.addfile(info, io.BytesIO(content))
            (assets / name).write_bytes(data.getvalue())
        sha256s = {
            name: hashlib.sha256((assets / name).read_bytes()).hexdigest()
            for name in (check_safe_cxx.TARBALL_NAME, check_safe_cxx.STD_HEADERS_NAME)
        }
        with mock.patch.object(check_safe_cxx, "ASSET_URL", assets.as_uri() + "/"), mock.patch.object(
            check_safe_cxx, "TARBALL_SHA256", sha256s[check_safe_cxx.TARBALL_NAME]
        ), mock.patch.object(check_safe_cxx, "STD_HEADERS_SHA256", sha256s[check_safe_cxx.STD_HEADERS_NAME]):
            compiler = check_safe_cxx.install_toolchain(self.tmp_root / "isolated")
            self.assertTrue(compiler.is_file())
            with mock.patch.object(check_safe_cxx, "TARBALL_SHA256", "0" * 64):
                with self.assertRaises(check_safe_cxx.DriverError):
                    check_safe_cxx.install_toolchain(self.tmp_root / "isolated-bad")

    def test_download_failure_raises_driver_error(self):
        with mock.patch.object(check_safe_cxx, "ASSET_URL", "file:///nonexistent/safec-release/"):
            with self.assertRaises(check_safe_cxx.DriverError):
                check_safe_cxx.download_asset(
                    check_safe_cxx.TARBALL_NAME, check_safe_cxx.TARBALL_SHA256, self.tmp_root / "missing.tgz"
                )

    def test_real_pinned_toolchain_when_available(self):
        safecxx = os.environ.get("SAFECXX")
        if not safecxx or not Path(safecxx).is_file():
            self.skipTest("SAFECXX not set to a local pinned toolchain")
        version = subprocess.run([safecxx, "--version"], capture_output=True, text=True, check=False)
        if f"Safe C {check_safe_cxx.EXPECTED_VERSION}" not in version.stdout:
            self.skipTest("local SAFECXX is not the pinned release")
        result = subprocess.run(
            [sys.executable, str(SCRIPT), "--safec++", safecxx],
            cwd=REPO_ROOT,
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("0 error(s)", result.stdout)


if __name__ == "__main__":
    unittest.main()
