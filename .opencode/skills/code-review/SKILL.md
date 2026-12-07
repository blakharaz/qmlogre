---
name: Local code review
description: Self-review local changes against this repo's CI, SonarCloud and CodeRabbit-style checks before pushing; use instead of waiting for bot-review round-trips.
---

# Local code review

Use this when a change is ready to be reviewed or pushed, especially on a slice PR
that must pass the build matrix, clang-format, qmllint/actionlint, SonarCloud and
CodeRabbit. The goal is to find the findings locally, in one pass, rather than in
successive CI/bot rounds.

Load the vendored `cpp` skill first — it is the MIT-licensed C++ conventions hub
from `nerdneilsfield/skills` and supplies the language/ownership/interface rules.
This skill adds this repository's gates and its recurring finding patterns. Two
focused references are consulted only when the diff touches their area:
`references/cmake-build.md` (CMake, install/export, CI wiring) and
`references/qml-qt.md` (QML, Qt Quick, input and teardown).

Repository overrides of the upstream hub's defaults: this project is **C++20**
(not C++23), uses **Qt Test + CTest** (not Catch2), and keeps its existing Qt/Ogre
dependencies; do not propose library or standard upgrades as review findings.

## Scope

1. Establish what is new: `git status --short`, `git log --oneline origin/main..HEAD`,
   and `git diff --check`.
2. Review `git diff origin/main...HEAD` plus uncommitted changes. Only changed/new
   lines are review targets; existing quirks are context, not work items.
3. Read `.github/workflows/ci.yml` and `sonar-project.properties` for the active
   gates. CI's clang-format is 21.1.8 while the local one is newer, so v21 is
   authoritative on formatting.

## Sequence

1. **Mechanical gates first** (a finding here is cheaper than a review finding).
   Use only gates that exist at the revision under review; report an absent gate
   as unavailable, never as passing:
   - `clang-format --dry-run --Werror` on all tracked `*.cpp`/`*.h` with both the
     local version and 21 in a container. Pass filenames to the container as
     NUL-delimited data on stdin — never interpolate a filename into `sh -c` —
     and mount the checkout read-only for the dry-run check (see
     `references/recurring-findings.md`).
   - `actionlint` on `.github/workflows/*.yml`; `sh -n` on changed shell scripts.
   - Configure and build the variants this revision actually defines: check
     `CMakeLists.txt` for `OGREQML_SHARED`, `OGREQML_COVERAGE`, `enable_testing()`
     and registered tests before using `-DOGREQML_SHARED=ON`,
     `-DOGREQML_COVERAGE=ON` or `ctest`.
   - For packaging/config changes: if `scripts/verify-installed-package.sh`
     exists, run it with both an automatic and an explicit prefix; otherwise say
     the installed-package check is unavailable.
   - For runtime/UI changes: always bound the smoke run, e.g.
     `timeout 5s ./run.sh` (PLAN.md). Exit 124 means it was still running when
     killed (good); 134/139 mean abort/segfault (bad). `run.sh` launches
     `build/OgreQmlProto`, so check only markers that binary emits. The
     `consumer: window mapped` and `consumer: overlay ready` markers belong to
     `examples/consumer/main.cpp` and are checked by the installed-package
     script's consumer run, not by `run.sh`; if that emitter is absent from the
     revision, the marker check is unavailable.
2. **Review pass**: read every hunk and check it against
   `references/recurring-findings.md`. Look for lifecycle, ownership, API-contract
   and cross-resource problems before style.
3. **Sonar-style pass**: on new code, check for raw `new`/`delete`, non-const
   pointers that could be `const`, grouped declarations that need init-statements,
   manual string concatenation (`std::format`), C arrays in tests (`std::array`),
   copy/move semantics after a destructor, name hiding/shadowing, and deep nesting.
   External C APIs that force `void*` may be annotated `// NOSONAR` with a reason.
4. **Fix and re-verify only when authorized**: a review request authorizes only
   reading and reporting. A request for fixes authorizes edits and gate re-runs,
   but **not** commits or pushes. Commit only if the user explicitly asks for a
   commit, and push only if they explicitly ask for a push. Do not post
   `@coderabbitai review` comments — CodeRabbit runs on PR changes by itself.

## Reporting

Report each finding as `path:line — severity — failing scenario — concrete fix`,
then state which gates were re-run. A finding without a falsifiable failing
scenario is a preference, not a finding. When fixes were not authorized, report
valid findings as **open** with that scenario and fix — do not claim they were
addressed. A specific reason is required only when marking a finding **not
applicable**.
