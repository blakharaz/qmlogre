#!/usr/bin/env python3
"""Tests for scripts/nightly-tracker.sh (issue #8 follow-up).

The report job's tracker logic was inline in .github/workflows/nightly.yml.
Probed against a fake `gh` under GitHub's default run shell before the
extraction, the inline step had three failure modes on #8's acceptance rule
("a nightly red ... is triaged via a tracked issue"):

  - one transient `gh issue list` failure killed the step without creating
    or commenting any tracker - that red nightly was silently untracked;
  - an open issue with the exact tracker title but without the tracker
    labels absorbed the report (commented on the unrelated issue);
  - the search carried no --limit, so gh's default 30-result window could
    hide the existing tracker behind `in:title` substring matches.

These tests pin the hardened behaviour of the extracted script with a fake
`gh`, so they run without network access or a GitHub token (same pattern as
tests/test_clang_tidy_check.py). The script's `jq` filtering runs against the
real `jq` (preinstalled on the GitHub ubuntu runner images — nightly.yml used
it inline before the extraction); only `gh` is faked.

The retry tests also pin that a create whose response was lost is checked for
landing (direct label-filtered listing) before any retry, that a tracker found
there without this run's report gets the report commented on it (matched by
the report's complete header line, so a longer run ID is not taken for a
prefix match), and that tracker policy variables inherited from the caller's
environment cannot change what the suite runs (run_tracker clears them before
applying its own defaults).
"""

import json
import os
import stat
import subprocess
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
TRACKER = REPO_ROOT / "scripts" / "nightly-tracker.sh"

TITLE = "Nightly CI failure tracking"

FAKE_GH = """#!/usr/bin/env python3
import json
import os
import sys

mode = os.environ.get("FAKE_GH_MODE", "none")
title = "Nightly CI failure tracking"

argv = sys.argv[1:]
entry = {"argv": argv}

# Dump the body file of comment/create calls so tests can assert content.
if "--body-file" in argv:
    body_path = argv[argv.index("--body-file") + 1]
    with open(body_path, encoding="utf-8") as handle:
        entry["body"] = handle.read()

log = os.environ.get("FAKE_GH_LOG")
if log:
    with open(log, "a", encoding="utf-8") as handle:
        handle.write(json.dumps(entry) + "\\n")

# Call counter (for the retry modes).
state_file = os.environ.get("FAKE_GH_STATE")
count = 0
if state_file:
    if os.path.exists(state_file):
        with open(state_file, encoding="utf-8") as handle:
            count = int(handle.read().strip() or 0)
    with open(state_file, "w", encoding="utf-8") as handle:
        handle.write(str(count + 1))

owned = {"number": 7, "title": title,
         "labels": [{"name": "ci"}, {"name": "infrastructure"}]}
dupe = {"number": 13, "title": title,
        "labels": [{"name": "ci"}, {"name": "infrastructure"}]}
foreign = {"number": 42, "title": title, "labels": [{"name": "bug"}]}
decoy = {"number": 9, "title": title + " follow-up",
         "labels": [{"name": "ci"}, {"name": "infrastructure"}]}
# What a "lost response" create leaves behind: the issue exists on GitHub.
landed = {"number": 99, "title": title,
          "labels": [{"name": "ci"}, {"name": "infrastructure"}]}

if argv[:2] == ["issue", "list"]:
    # Search-index listing (--search) vs direct listing (label-filtered).
    direct = "--search" not in argv
    failing = False
    if mode == "list-fail-always":
        failing = True
    elif mode == "list-fail-then-owned":
        failing = count < int(os.environ.get("FAKE_GH_FAIL_N", "2"))
    elif mode == "create-lost-response-check-fail" and direct:
        failing = True
    if failing:
        print("gh: HTTP 502: Bad gateway (simulated)", file=sys.stderr)
        sys.exit(1)
    created_path = os.environ.get("FAKE_GH_CREATED")
    created = bool(created_path) and os.path.exists(created_path)
    if mode == "create-lost-response" and direct:
        issues = [landed] if created else []
    elif mode in ("create-lost-response", "create-lost-response-check-fail"):
        # The search index has not caught up with the just-filed issue.
        issues = []
    elif mode in ("create-rejected-stale-search", "create-rejected-prefix-run"):
        # The search index omits the existing tracker; the direct listing
        # (label-filtered) still returns it.
        issues = [owned] if direct else []
    else:
        issues = {
            "none": [],
            "owned": [owned],
            "foreign": [foreign],
            "decoy": [decoy],
            "dupes": [owned, dupe],
            "owned-and-foreign": [owned, foreign],
            "list-fail-then-owned": [owned],
            "comment-fail": [owned],
            "create-fail": [],
        }.get(mode, [])
    print(json.dumps(issues))
    sys.exit(0)

if argv[:2] == ["issue", "view"]:
    run_url = "{}/{}/actions/runs/{}".format(
        os.environ["GITHUB_SERVER_URL"], os.environ["GITHUB_REPOSITORY"],
        os.environ["GITHUB_RUN_ID"])
    if mode == "create-lost-response" and argv[2] == "99":
        # The issue this create landed: its body carries this run's report.
        print(json.dumps({"body": f"Nightly run {run_url} ended red.",
                          "comments": []}))
        sys.exit(0)
    if mode == "create-rejected-stale-search" and argv[2] == "7":
        # A pre-existing tracker: only older runs are recorded on it.
        print(json.dumps({
            "body": "Nightly run https://github.com/o/r/actions/runs/1 ended red.",
            "comments": [{"body":
                          "Nightly run https://github.com/o/r/actions/runs/2 ended red."}],
        }))
        sys.exit(0)
    if mode == "create-rejected-prefix-run" and argv[2] == "7":
        # The tracker records run 1234, whose URL has this run's URL (run
        # 123) as a string prefix - but it is a different run.
        print(json.dumps({
            "body": "Nightly run https://github.com/o/r/actions/runs/1234 ended red.",
            "comments": [],
        }))
        sys.exit(0)
    print(f"fake-gh: unhandled issue view {argv}", file=sys.stderr)
    sys.exit(2)

if argv[:2] == ["issue", "comment"]:
    if mode == "comment-fail":
        print("gh: HTTP 502: Bad gateway (simulated)", file=sys.stderr)
        sys.exit(1)
    print(f"https://github.com/o/r/issues/{argv[2]}")
    sys.exit(0)

if argv[:2] == ["issue", "create"]:
    if mode == "create-fail":
        print("gh: HTTP 502: Bad gateway (simulated)", file=sys.stderr)
        sys.exit(1)
    if mode in ("create-rejected-stale-search", "create-rejected-prefix-run"):
        # GitHub rejected the create before acceptance: nothing was filed.
        print("gh: HTTP 500: Internal Server Error (simulated)", file=sys.stderr)
        sys.exit(1)
    if mode == "create-lost-response":
        # First create: GitHub accepts it, gh loses the response and exits 1.
        # A retried create would be accepted too — a second tracker.
        created_path = os.environ.get("FAKE_GH_CREATED")
        if created_path and not os.path.exists(created_path):
            with open(created_path, "w", encoding="utf-8") as handle:
                handle.write("99")
            print("gh: error reading response from api.github.com (simulated)",
                  file=sys.stderr)
            sys.exit(1)
        print("https://github.com/o/r/issues/100")
        sys.exit(0)
    if mode == "create-lost-response-check-fail":
        # Same lost response, but the landing check cannot run either.
        created_path = os.environ.get("FAKE_GH_CREATED")
        if created_path:
            with open(created_path, "w", encoding="utf-8") as handle:
                handle.write("99")
        print("gh: error reading response from api.github.com (simulated)",
              file=sys.stderr)
        sys.exit(1)
    print("https://github.com/o/r/issues/99")
    sys.exit(0)

print(f"fake-gh: unhandled invocation {argv}", file=sys.stderr)
sys.exit(2)
"""


class NightlyTrackerScriptTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self.fake_bin = self.root / "bin"
        self.fake_bin.mkdir()
        self.gh = self.fake_bin / "gh"
        self.gh.write_text(FAKE_GH, encoding="utf-8")
        self.gh.chmod(self.gh.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
        self.log = self.root / "gh.log"
        self.state = self.root / "gh-state"
        self.state.write_text("0", encoding="utf-8")
        self.created = self.root / "gh-created"

    def tearDown(self):
        self.tmp.cleanup()

    def run_tracker(self, mode="none", vulkan="failure", refresh="success",
                    extra_args=None, attempts=None):
        env = dict(os.environ)
        # Inherited tracker policy must not leak into the tests: e.g. an
        # exported NIGHTLY_TRACKER_ATTEMPTS=1 would break the retry tests,
        # and an exported search limit would break the --limit assertion.
        for knob in ("NIGHTLY_TRACKER_ATTEMPTS", "NIGHTLY_TRACKER_RETRY_DELAY_S",
                     "NIGHTLY_TRACKER_SEARCH_LIMIT"):
            env.pop(knob, None)
        env["PATH"] = str(self.fake_bin) + os.pathsep + env["PATH"]
        env["FAKE_GH_MODE"] = mode
        env["FAKE_GH_LOG"] = str(self.log)
        env["FAKE_GH_STATE"] = str(self.state)
        env["FAKE_GH_FAIL_N"] = "2"
        env["FAKE_GH_CREATED"] = str(self.created)
        # No sleeping in tests; the retry policy itself stays pinned.
        env["NIGHTLY_TRACKER_RETRY_DELAY_S"] = "0"
        if attempts is not None:
            env["NIGHTLY_TRACKER_ATTEMPTS"] = str(attempts)
        env.update(
            GITHUB_SERVER_URL="https://github.com",
            GITHUB_REPOSITORY="o/r",
            GITHUB_RUN_ID="123",
            GH_TOKEN="x",
        )
        args = [str(TRACKER), vulkan, refresh]
        if extra_args is not None:
            args = [str(TRACKER)] + extra_args
        return subprocess.run(args, env=env, capture_output=True, text=True,
                              timeout=60)

    def gh_calls(self):
        if not self.log.exists():
            return []
        with self.log.open(encoding="utf-8") as handle:
            return [json.loads(line)["argv"] for line in handle if line.strip()]

    def gh_entries(self):
        if not self.log.exists():
            return []
        with self.log.open(encoding="utf-8") as handle:
            return [json.loads(line) for line in handle if line.strip()]

    def assert_body_reports_run(self, entry):
        body = entry.get("body", "")
        self.assertIn("https://github.com/o/r/actions/runs/123", body)
        self.assertIn("| vulkan-lavapipe | failure |", body)
        self.assertIn("| toolchain-refresh | success |", body)

    def test_comments_the_existing_tracker(self):
        result = self.run_tracker(mode="owned")
        self.assertEqual(result.returncode, 0, result.stderr)
        comments = [c for c in self.gh_calls() if c[:2] == ["issue", "comment"]]
        creates = [c for c in self.gh_calls() if c[:2] == ["issue", "create"]]
        self.assertEqual(len(comments), 1)
        self.assertEqual(comments[0][2], "7")
        self.assertEqual(creates, [])
        self.assert_body_reports_run(self.gh_entries()[1])

    def test_creates_a_labeled_tracker_when_absent(self):
        result = self.run_tracker(mode="none")
        self.assertEqual(result.returncode, 0, result.stderr)
        creates = [c for c in self.gh_calls() if c[:2] == ["issue", "create"]]
        self.assertEqual(len(creates), 1)
        self.assertIn("--title", creates[0])
        self.assertEqual(creates[0][creates[0].index("--title") + 1], TITLE)
        labels = [creates[0][i + 1] for i, a in enumerate(creates[0]) if a == "--label"]
        self.assertEqual(sorted(labels), ["ci", "infrastructure"])
        self.assert_body_reports_run(self.gh_entries()[1])

    def test_substring_title_decoys_are_not_selected(self):
        # `in:title` is substring matching: a "…follow-up" issue must not
        # absorb the report (the exact-title filter predates this script).
        result = self.run_tracker(mode="decoy")
        self.assertEqual(result.returncode, 0, result.stderr)
        comments = [c for c in self.gh_calls() if c[:2] == ["issue", "comment"]]
        creates = [c for c in self.gh_calls() if c[:2] == ["issue", "create"]]
        self.assertEqual(comments, [])
        self.assertEqual(len(creates), 1)

    def test_foreign_title_collision_fails_closed(self):
        # Same title but without the tracker labels: commenting would route
        # the report into an unrelated issue; creating would duplicate the
        # title. The step must fail loudly instead.
        result = self.run_tracker(mode="foreign")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("::error::", result.stderr)
        self.assertIn("42", result.stderr)
        comments = [c for c in self.gh_calls() if c[:2] == ["issue", "comment"]]
        creates = [c for c in self.gh_calls() if c[:2] == ["issue", "create"]]
        self.assertEqual(comments, [])
        self.assertEqual(creates, [])

    def test_owned_tracker_wins_and_warns_about_foreign(self):
        result = self.run_tracker(mode="owned-and-foreign")
        self.assertEqual(result.returncode, 0, result.stderr)
        comments = [c for c in self.gh_calls() if c[:2] == ["issue", "comment"]]
        self.assertEqual(len(comments), 1)
        self.assertEqual(comments[0][2], "7")
        self.assertIn("::warning::", result.stderr)

    def test_duplicate_trackers_report_on_the_oldest(self):
        result = self.run_tracker(mode="dupes")
        self.assertEqual(result.returncode, 0, result.stderr)
        comments = [c for c in self.gh_calls() if c[:2] == ["issue", "comment"]]
        self.assertEqual(len(comments), 1)
        self.assertEqual(comments[0][2], "7")  # lowest number = oldest
        self.assertIn("::warning::", result.stderr)

    def test_transient_lookup_failure_is_retried(self):
        # Two failing list calls, then the owned result: the report lands
        # instead of the red nightly going untracked.
        result = self.run_tracker(mode="list-fail-then-owned")
        self.assertEqual(result.returncode, 0, result.stderr)
        lists = [c for c in self.gh_calls() if c[:2] == ["issue", "list"]]
        self.assertEqual(len(lists), 3)
        comments = [c for c in self.gh_calls() if c[:2] == ["issue", "comment"]]
        self.assertEqual(len(comments), 1)
        self.assertEqual(comments[0][2], "7")

    def test_persistent_lookup_failure_is_fail_closed(self):
        # Every list call fails: the step must exit non-zero and must NOT
        # create a tracker - a duplicate/incorrect queue beats silence, but
        # a blind create after a failed lookup is what splits triage.
        result = self.run_tracker(mode="list-fail-always")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("::error::", result.stderr)
        creates = [c for c in self.gh_calls() if c[:2] == ["issue", "create"]]
        self.assertEqual(creates, [])

    def test_retry_count_is_honored(self):
        result = self.run_tracker(mode="list-fail-always", attempts=2)
        self.assertNotEqual(result.returncode, 0)
        lists = [c for c in self.gh_calls() if c[:2] == ["issue", "list"]]
        self.assertEqual(len(lists), 2)

    def test_comment_failure_exits_nonzero(self):
        result = self.run_tracker(mode="comment-fail")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("::error::", result.stderr)

    def test_create_failure_exits_nonzero(self):
        result = self.run_tracker(mode="create-fail")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("::error::", result.stderr)

    def test_create_lost_response_does_not_file_a_second_tracker(self):
        # GitHub accepted the create but gh lost the response (exit 1). A
        # blind retry would file a second tracker; the script must detect
        # the landed issue via a direct (non-search) listing and treat it
        # as success. Exactly one create call, exit 0.
        result = self.run_tracker(mode="create-lost-response")
        self.assertEqual(result.returncode, 0, result.stderr)
        creates = [c for c in self.gh_calls() if c[:2] == ["issue", "create"]]
        self.assertEqual(len(creates), 1)
        directs = [c for c in self.gh_calls()
                   if c[:2] == ["issue", "list"] and "--search" not in c]
        self.assertGreaterEqual(len(directs), 1)
        # The landed issue already carries this run's report (its body): no
        # duplicate comment is needed.
        comments = [c for c in self.gh_calls() if c[:2] == ["issue", "comment"]]
        self.assertEqual(comments, [])

    def test_create_rejected_with_stale_search_reports_to_existing_tracker(self):
        # The search index omitted an existing tracker, and the create then
        # failed before acceptance. The direct landing check finds the
        # existing tracker - but it does NOT contain this run's report, so
        # exiting success would silently leave the red nightly untracked.
        # The script must comment the report on it, with no second create.
        result = self.run_tracker(mode="create-rejected-stale-search")
        self.assertEqual(result.returncode, 0, result.stderr)
        creates = [c for c in self.gh_calls() if c[:2] == ["issue", "create"]]
        self.assertEqual(len(creates), 1)
        comments = [c for c in self.gh_calls() if c[:2] == ["issue", "comment"]]
        self.assertEqual(len(comments), 1)
        self.assertEqual(comments[0][2], "7")
        comment_entry = [e for e in self.gh_entries()
                         if e["argv"][:2] == ["issue", "comment"]][0]
        self.assert_body_reports_run(comment_entry)

    def test_create_rejected_with_prefix_run_url_reports_to_existing_tracker(self):
        # A tracker mentioning run 1234 carries this run's URL (run 123) as a
        # string prefix. Treating that as this run's report would exit 0
        # without recording the current run; the match must not accept a URL
        # prefix. The script must comment the report on the tracker.
        result = self.run_tracker(mode="create-rejected-prefix-run")
        self.assertEqual(result.returncode, 0, result.stderr)
        creates = [c for c in self.gh_calls() if c[:2] == ["issue", "create"]]
        self.assertEqual(len(creates), 1)
        comments = [c for c in self.gh_calls() if c[:2] == ["issue", "comment"]]
        self.assertEqual(len(comments), 1)
        self.assertEqual(comments[0][2], "7")
        comment_entry = [e for e in self.gh_entries()
                         if e["argv"][:2] == ["issue", "comment"]][0]
        self.assert_body_reports_run(comment_entry)

    def test_create_landing_check_failure_does_not_create_again(self):
        # If the post-failure landing check cannot run, the script must fail
        # closed instead of retrying a create that may already have landed.
        result = self.run_tracker(mode="create-lost-response-check-fail")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("::error::", result.stderr)
        creates = [c for c in self.gh_calls() if c[:2] == ["issue", "create"]]
        self.assertEqual(len(creates), 1)

    def test_search_carries_an_explicit_limit(self):
        # gh's default 30-result window can hide the existing tracker behind
        # substring matches; the search must carry its own --limit.
        result = self.run_tracker(mode="owned")
        self.assertEqual(result.returncode, 0, result.stderr)
        lists = [c for c in self.gh_calls() if c[:2] == ["issue", "list"]]
        self.assertEqual(len(lists), 1)
        self.assertIn("--limit", lists[0])
        limit_value = lists[0][lists[0].index("--limit") + 1]
        self.assertGreaterEqual(int(limit_value), 100)

    def test_green_run_is_a_noop(self):
        result = self.run_tracker(mode="none", vulkan="success", refresh="success")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.gh_calls(), [])

    def test_missing_arguments_fail_fast(self):
        result = self.run_tracker(extra_args=["failure"])
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("usage", result.stderr.lower())
        self.assertEqual(self.gh_calls(), [])


if __name__ == "__main__":
    unittest.main()
