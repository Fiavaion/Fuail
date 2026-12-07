# Contributing to Fuáil

Thank you for helping. Fuáil is MIT-licensed and accepts contributions under the
[Developer Certificate of Origin](https://developercertificate.org/) (DCO). There is no CLA.

## Sign off every commit

Add a `Signed-off-by` line to each commit to certify that you wrote it, or otherwise have the
right to submit it under the project's licence:

```
git commit -s -m "Describe the change"
```

The sign-off must use your real name, or a name you are known by, and an email address you
control. CI rejects a pull request if any of its commits lacks a sign-off.

## Before you open a pull request

- Read `PRD.md`. Section 3 lists binding design decisions (D1 to D23); a change that deviates
  from one needs an agreed amendment first.
- Cite requirement IDs (`FR-…`, `NFR-…`) in commit messages and test names.
- New dependencies, assets, datasets and model weights must use a licence on the D14 allowlist
  (assets: CC0 or CC BY only; fonts may also be SIL OFL-1.1). Record them in `third_party/dependencies.json` and
  `THIRD_PARTY.md`. Fetched libraries go in `cmake/dependencies.cmake` as `FetchContent_Declare`
  pinned by `URL_HASH SHA256` (or a commit SHA); vendored folders under `third_party/` or
  `assets/` need a manifest entry with a `"path"`. CI rejects any other way of adding one.
- Every user-facing string goes in both `en` and `ga` string tables (D17). CI enforces this.
- Format C++ with clang-format 23.1.2 (`.clang-format`); CI checks it.
