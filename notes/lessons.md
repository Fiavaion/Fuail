# Lessons ledger

Record lessons when they happen, not afterwards. Tag the code where the insight lands with
`LESSON-{ARCH|BUG|PERF|API|UI|TEST|BUILD}-NNN: one-line summary`, then add the full entry
here. A recorded root cause is a bug that can't silently come back.

Entry format:

```markdown
#### LESSON-BUG-001: <title>
**Problem:** observable symptom
**Root cause:** the real reason
**Fix:** what resolved it
**Prevention:** how to avoid it next time
**Location:** file:line · **Impact:** high/med/low
```

## Entries

#### LESSON-TEST-001: A gate that fails on one bad input can still be bypassed
**Problem:** The D14 licence check failed on a GPL dependency in the demonstration PR, but a review showed the same GPL code entered through `ExternalProject_Add`, CPM, `find_package`, a vendored folder or an unpinned URL still passed.
**Root cause:** The checker recognised only literal `FetchContent_Declare` calls; the demonstration exercised only that route.
**Fix:** The checker now rejects every other route, requires pinning, and maps vendored folders to manifest entries.
**Prevention:** When writing a policy gate, list the ways around it and test each one, not just the way through it.
**Location:** `tools/ci/check_licences.py` · **Impact:** high

#### LESSON-BUILD-001: A CI job that fails in about a second is a runner problem
**Problem:** The macOS job failed in 1 s with no log.
**Root cause:** The `macos-14` runner image was retired ("configuration 'macos-14-arm64-us-default' is not supported").
**Fix:** Moved to `macos-15`.
**Prevention:** On a seconds-long failure, read the job's annotations (`gh api .../check-runs/<id>/annotations`) before the code.
**Location:** `.github/workflows/ci.yml` · **Impact:** med

#### LESSON-BUILD-002: doctest under Clang trips `-Werror` on newer standard libraries
**Problem:** The unit-test target failed to compile on Linux clang.
**Root cause:** doctest 2.4.12 always includes `<ciso646>` under Clang; libstdc++ 15 (and recent libc++) flags it with `#warning` in C++20.
**Fix:** `-Wno-#warnings` on the unit-test target only, for Clang and AppleClang.
**Prevention:** Keep `-Werror` first-party only, and expect third-party headers to need narrow, commented exceptions.
**Location:** `tests/unit/CMakeLists.txt` · **Impact:** low

#### LESSON-BUILD-003: clang-tidy results differ between Windows and Linux
**Problem:** `performance-enum-size` flagged `enum class Language : std::size_t` in CI but not in the local Windows run.
**Root cause:** Different standard library and target headers produce different findings.
**Fix:** One-byte base type.
**Prevention:** Treat the Linux CI lint as authoritative; a clean local run is a pre-check, not proof.
**Location:** `fuail-core/include/fuail/core/i18n.hpp` · **Impact:** low
