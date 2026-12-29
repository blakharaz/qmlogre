#!/bin/sh
# Wrapper for the CTest smoke-matrix cases (issue #99, CodeRabbit review of PR #108).
#
# Why this exists: CTest ignores the test process's exit status once
# PASS_REGULAR_EXPRESSION matches (measured with CMake 4.5.2: output matching
# the PASS regex + exit 1 => "Passed"). The demo prints "Smoke run PASSED"
# before teardown (demo/main.cpp SmokeWatch::frameEnded), so a nonzero exit
# after the marker - a sanitizer leak report at process exit, a teardown
# crash, an xvfb-run failure - would otherwise pass silently. This wrapper
# keeps the AGENTS.md design promises instead of hiding anything:
#
#   - it prints the full command (one argument per line) before running it,
#     so the test log shows the exact flags;
#   - the child inherits stdout/stderr, so all output passes through verbatim;
#   - it prints "smoke-wrapper: exit status N" after the child and exits with
#     the child's own status; the smoke cases' FAIL_REGULAR_EXPRESSION turns
#     any nonzero N into a CTest failure (decimal statuses never have a
#     leading zero, so [1-9] on the first digit catches every nonzero value).
#
# POSIX sh only (dash on the CI image); no bashisms.
printf '+ %s\n' "$@"
"$@"
status=$?
printf 'smoke-wrapper: exit status %d\n' "$status"
exit "$status"