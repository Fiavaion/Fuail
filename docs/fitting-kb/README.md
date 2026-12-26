# The fitting knowledge base

Short entries on what a fault in the fit of a garment looks like, what usually causes it and what a
pattern cutter tries. The fit tutor (FR-AI-02 stage 2) passes the entries that match the fit
report's findings to the language model, as its only source of fitting advice. They are compiled into
the program.

**Status:** written for this project from general pattern-cutting practice. Not yet reviewed by a
fashion tutor, which has to happen before a release (PRD Q10).

**Licence:** the entries in this folder are released under
[CC BY 4.0](https://creativecommons.org/licenses/by/4.0/), credited to "the Fuáil contributors". The
rest of the repository is MIT.

## The form of an entry

One Markdown file each, 100 to 200 words, in this order:

- `# ` and a title;
- `Covers:` and the findings it is for, with commas between. A finding is named as in
  `docs/formats/fit-report.md` and `FindingKind` in `fuail/core/fit.hpp`; for `tight`, `at` and the
  body measurements it covers, for example `Covers: tight at hip, high_hip`;
- `## What you see`, `## Likely causes` and `## What to try`.

Every finding, and every measurement a garment can be tight at, must have an entry: a unit test
fails when one is missing. Write in the words of a workroom, say nothing that depends on one
particular garment, and do not describe the person wearing it.
