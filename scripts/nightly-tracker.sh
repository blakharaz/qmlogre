#!/bin/sh
# Track a red nightly run in the rolling tracking issue (issue #8, CI_PLAN.md §4.3).
#
# Extracted from the inline step of .github/workflows/nightly.yml's report job
# so the tracker logic has a testable seam: tests/test_nightly_tracker.py
# drives it against a fake `gh` (same pattern as tests/test_clang_tidy_check.py).
#
# Behaviour pinned by that suite (the inline step's failure modes, measured
# against a fake gh before the extraction, are in the test module docstring):
#
#   - the tracker is found by EXACT title among open issues whose labels are
#     the ones this script creates (ci + infrastructure). A same-titled issue
#     without those labels is a collision: reported as an error, never
#     commented on (an unrelated issue must not absorb nightly reports), and
#     no same-titled duplicate is created either.
#   - every `gh` API call is retried NIGHTLY_TRACKER_ATTEMPTS times (default
#     3) with NIGHTLY_TRACKER_RETRY_DELAY_S between them (default 5). A
#     lookup that still fails exits non-zero WITHOUT creating a tracker -
#     a blind create after a failed lookup duplicates the queue; a red
#     nightly must stay visibly untracked instead.
#   - a failed create is checked for landing before any retry (a direct
#     label-filtered listing, not the lagging search index): GitHub can
#     accept the create while gh exits non-zero on a lost response, and a
#     blind retry would file a second tracker. If the found tracker already
#     carries this run's report (its body), the run is tracked; if the
#     search had merely missed a pre-existing tracker, the report is commented
#     on it instead. A landing check that fails exits non-zero instead of
#     creating again.
#   - the search carries an explicit --limit: `in:title` is substring
#     matching and gh's default 30-result window could hide the existing
#     tracker behind decoy matches.
#
# Usage: nightly-tracker.sh <vulkan-result> <refresh-result>
# Env:   GITHUB_SERVER_URL, GITHUB_REPOSITORY, GITHUB_RUN_ID, GH_TOKEN
#        (the workflow supplies all four). NIGHTLY_TRACKER_ATTEMPTS,
#        NIGHTLY_TRACKER_RETRY_DELAY_S and NIGHTLY_TRACKER_SEARCH_LIMIT
#        override the policy knobs (tests set the delay to 0).
#
# POSIX sh only (dash on the runner); no bashisms, matching smoke-wrapper.sh.

set -eu

if [ "$#" -ne 2 ]; then
  printf 'usage: %s <vulkan-result> <refresh-result>\n' "$0" >&2
  exit 2
fi
vulkan_result=$1
refresh_result=$2

: "${GITHUB_SERVER_URL:?GITHUB_SERVER_URL not set}"
: "${GITHUB_REPOSITORY:?GITHUB_REPOSITORY not set}"
: "${GITHUB_RUN_ID:?GITHUB_RUN_ID not set}"
: "${GH_TOKEN:?GH_TOKEN not set}"

tracker_title="Nightly CI failure tracking"
attempts=${NIGHTLY_TRACKER_ATTEMPTS:-3}
delay=${NIGHTLY_TRACKER_RETRY_DELAY_S:-5}
search_limit=${NIGHTLY_TRACKER_SEARCH_LIMIT:-200}

# Defensive guard: a green invocation tracks nothing (the workflow's `if:`
# only reaches this script on a red run; manual calls must not file issues).
if [ "$vulkan_result" = "success" ] && [ "$refresh_result" = "success" ]; then
  printf 'both nightly categories succeeded - nothing to track\n'
  exit 0
fi

run_url="$GITHUB_SERVER_URL/$GITHUB_REPOSITORY/actions/runs/$GITHUB_RUN_ID"
body=$(mktemp)
trap 'rm -f "$body"' EXIT
{
  printf 'Nightly run %s ended red.\n\n' "$run_url"
  printf '| category | result |\n|---|---|\n'
  printf '| vulkan-lavapipe | %s |\n' "$vulkan_result"
  printf '| toolchain-refresh | %s |\n' "$refresh_result"
  printf '\n'
  printf 'Nightly jobs never gate PRs (CI_PLAN.md §4.3); artifacts are on the run page: `nightly-vulkan`, `nightly-toolchain-refresh`.\n'
} > "$body"

# Retry a gh API call: transient runner-network failures are the measured
# failure mode this script exists to survive. The final failure prints an
# ::error:: annotation and returns non-zero; callers run under `set -e`, so
# the step dies visibly instead of silently skipping the tracking. Comments
# go through here (the residual at-least-once risk is a duplicate comment on
# the same tracker, harmless). Creates do NOT: `gh issue create` can succeed
# server-side and still exit non-zero when the response is lost, so a blind
# retry would file a second tracker; the create retry below runs a landing
# check (`tracker_landed_direct`) before trying again.
gh_retry() {
  gh_retry_label=$1
  shift
  gh_retry_attempt=1
  while :; do
    if "$@"; then
      return 0
    fi
    if [ "$gh_retry_attempt" -ge "$attempts" ]; then
      printf '::error::%s failed after %s attempt(s) - this red nightly is NOT tracked; see the gh error above\n' \
        "$gh_retry_label" "$gh_retry_attempt" >&2
      return 1
    fi
    printf '::warning::%s: attempt %s failed, retrying\n' \
      "$gh_retry_label" "$gh_retry_attempt" >&2
    gh_retry_attempt=$((gh_retry_attempt + 1))
    sleep "$delay"
  done
}

# Lookup: per-attempt command substitution so a failed attempt cannot leave
# partial JSON behind (a file redirect shared across attempts would).
search="state:open in:title \"$tracker_title\""
list_attempt=1
list_json=""
while :; do
  if list_json=$(gh issue list -R "$GITHUB_REPOSITORY" \
        --search "$search" \
        --limit "$search_limit" \
        --json number,title,labels); then
    break
  fi
  if [ "$list_attempt" -ge "$attempts" ]; then
    printf '::error::tracker lookup failed after %s attempt(s) - this red nightly is NOT tracked; resolve the gh failure and re-run the report job (no tracker created, so the queue stays single)\n' \
      "$attempts" >&2
    exit 1
  fi
  printf '::warning::tracker lookup: attempt %s failed, retrying\n' "$list_attempt" >&2
  list_attempt=$((list_attempt + 1))
  sleep "$delay"
done

# One jq pass over the candidates: oldest owned tracker number (-1 = none),
# owned count, exact-title count, oldest foreign number (-1 = none).
# `any(...)` keeps the filter safe when a candidate carries no labels; owned
# means BOTH tracker labels are present.
if ! summary=$(printf '%s' "$list_json" | jq -r --arg t "$tracker_title" '
    def owned: any((.labels // [])[]; .name == "ci")
               and any((.labels // [])[]; .name == "infrastructure");
    [.[] | select(.title == $t)] as $exact |
    ($exact | map(select(owned))) as $o |
    ($exact | map(select(owned | not))) as $f |
    "\($o | map(.number) | sort | .[0] // -1) \($o | length) \($exact | length) \($f | map(.number) | sort | .[0] // -1)"'); then
  printf '::error::cannot parse the tracker search result\n' >&2
  exit 1
fi
if [ -z "$summary" ]; then
  printf '::error::tracker search returned no parseable result\n' >&2
  exit 1
fi
tracker=$(printf '%s' "$summary" | cut -d' ' -f1)
owned_count=$(printf '%s' "$summary" | cut -d' ' -f2)
exact_count=$(printf '%s' "$summary" | cut -d' ' -f3)
foreign_first=$(printf '%s' "$summary" | cut -d' ' -f4)
foreign_count=$((exact_count - owned_count))

# After a failed `gh issue create`, the issue may still exist: GitHub can
# accept the create while gh exits non-zero because the response was lost.
# Check the open issues directly — label-filtered, NOT `--search` (a
# just-created issue may not be search-indexed yet). Returns 0 with
# `landed_tracker` set to the oldest owned tracker number (exact title), 1
# when none exists; a check that still fails after retries exits non-zero
# instead of letting the create be retried.
landed_tracker=""
tracker_landed_direct() {
  landed_tracker=""
  landed_attempt=1
  while :; do
    if landed_json=$(gh issue list -R "$GITHUB_REPOSITORY" \
          --state open --label ci --label infrastructure \
          --limit 100 --json number,title,labels); then
      if ! landed_number=$(printf '%s' "$landed_json" | jq -r --arg t "$tracker_title" \
            '[.[] | select(.title == $t) | .number] | sort | .[0] // empty'); then
        printf '::error::cannot parse the tracker issue listing after a failed create - not creating again\n' >&2
        exit 1
      fi
      if [ -n "$landed_number" ]; then
        landed_tracker=$landed_number
        return 0
      fi
      return 1
    fi
    if [ "$landed_attempt" -ge "$attempts" ]; then
      printf '::error::cannot verify whether the failed tracker create landed after %s attempt(s) - not creating again; check the open trackers by hand (a duplicate tracker is worse than an untracked red)\n' \
        "$landed_attempt" >&2
      exit 1
    fi
    landed_attempt=$((landed_attempt + 1))
    sleep "$delay"
  done
}

# Does the tracker already carry this run's report? A freshly created issue
# has it in its body; a pre-existing tracker that the search index missed
# does not. Match the report's complete header line, not the bare run URL:
# run 123's URL is a string prefix of run 1234's, so a URL substring match
# would mistake another run's report for this one. A re-run keeps the run ID
# (and with it the header), so an already-recorded comment counts too.
# Returns 0 when present, 1 when absent; a view that cannot be read exits
# non-zero instead of creating again.
tracker_has_run() {
  has_run_tracker=$1
  has_run_header="Nightly run $run_url ended red."
  has_run_attempt=1
  while :; do
    if has_run_json=$(gh issue view "$has_run_tracker" -R "$GITHUB_REPOSITORY" \
          --json body,comments); then
      if ! has_run=$(printf '%s' "$has_run_json" | jq -r --arg h "$has_run_header" \
            '((.body // "") + "\n" + ([.comments[]?.body // ""] | join("\n"))) | contains($h)'); then
        printf '::error::cannot parse the tracker issue view (#%s) after a failed create - not creating again\n' "$has_run_tracker" >&2
        exit 1
      fi
      case "$has_run" in
        true) return 0 ;;
        false) return 1 ;;
        *)
          printf '::error::unexpected tracker issue view result (#%s) after a failed create - not creating again\n' "$has_run_tracker" >&2
          exit 1 ;;
      esac
    fi
    if [ "$has_run_attempt" -ge "$attempts" ]; then
      printf '::error::cannot verify whether tracker #%s already carries this run after %s attempt(s) - not creating again; re-run the report job if the report is missing\n' \
        "$has_run_tracker" "$has_run_attempt" >&2
      exit 1
    fi
    has_run_attempt=$((has_run_attempt + 1))
    sleep "$delay"
  done
}

if [ "$tracker" -ge 1 ]; then
  if [ "$owned_count" -gt 1 ]; then
    printf '::warning::%s open issues carry the tracker title and labels; reporting on the oldest (#%s) - close the duplicates\n' \
      "$owned_count" "$tracker" >&2
  fi
  if [ "$foreign_count" -gt 0 ]; then
    printf '::warning::%s open issue(s) carry the exact tracker title without the ci+infrastructure labels; not touching them - rename or relabel\n' \
      "$foreign_count" >&2
  fi
  gh_retry "tracker comment" gh issue comment "$tracker" \
    -R "$GITHUB_REPOSITORY" --body-file "$body"
elif [ "$foreign_count" -gt 0 ]; then
  printf '::error::%s open issue(s) carry the exact title "%s" without the tracker labels (ci+infrastructure) - oldest is #%s: rename or relabel it (or re-create the tracker by hand); refusing to comment on an unrelated issue or to file a same-titled duplicate, so this red nightly stays untracked\n' \
    "$foreign_count" "$tracker_title" "$foreign_first" >&2
  exit 1
else
  # Create with a landing check between attempts: a failed create may have
  # landed (lost response), and filing a second tracker is worse than one
  # retry's delay. A landed tracker counts as success; a check that cannot
  # run exits non-zero.
  create_attempt=1
  while :; do
    if gh issue create -R "$GITHUB_REPOSITORY" \
         --title "$tracker_title" \
         --label ci --label infrastructure \
         --body-file "$body"; then
      break
    fi
    if tracker_landed_direct; then
      if tracker_has_run "$landed_tracker"; then
        printf '::warning::tracker create: the failed attempt landed server-side - reusing #%s instead of creating another\n' \
          "$landed_tracker" >&2
      else
        printf '::warning::tracker create: the search index missed the existing tracker #%s - recording this run on it instead of creating another\n' \
          "$landed_tracker" >&2
        gh_retry "tracker comment" gh issue comment "$landed_tracker" \
          -R "$GITHUB_REPOSITORY" --body-file "$body"
      fi
      break
    fi
    if [ "$create_attempt" -ge "$attempts" ]; then
      printf '::error::tracker create failed after %s attempt(s) - this red nightly is NOT tracked; see the gh error above\n' \
        "$create_attempt" >&2
      exit 1
    fi
    printf '::warning::tracker create: attempt %s failed, retrying\n' \
      "$create_attempt" >&2
    create_attempt=$((create_attempt + 1))
    sleep "$delay"
  done
fi