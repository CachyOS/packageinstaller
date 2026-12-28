# Contributing to CachyOS Package Installer

## Reporting a problem

Search issues and PRs first. Give the version or commit, source and exact
package name, Flatpak ID or AppImage. For transactions, use **Show details**
and **Copy log**. Redact credentials, private URLs and personal information.

Include the smallest tested reproducer in the issue or PR when safe.
Give exact steps, attach minimal input or link a regression test. State
expected and actual results. If repeating it risks data loss,
share the original evidence and explain the limitation.

Skip speculative or declined fixes. Show a real failure or broken contract.
For features, give the task, workaround and a verifiable outcome.
Confirm niche changes, redesigns and new dependencies with a maintainer
before implementation.

## Checking a change

Install the [build dependencies](README.md#build-from-source) plus `clang`,
`llvm` and `python` on CachyOS. Run `./scripts/check` from the repo root
or select jobs with `./scripts/check build qml`. Local runs stop at the
first failure. CI runs each job independently. Limit parallelism with
`CMAKE_BUILD_PARALLEL_LEVEL`.

- `format` runs clang-format on tracked C++ sources and headers.
- `tidy` generates Qt files and runs clang-tidy on tracked translation units
  in the Clang Debug build under `build/check-tidy`.
- `build` builds the app and tests with Ninja in `build/check`
  (RelWithDebInfo), then runs CTest offscreen.
- `qml` runs `all_qmllint` in the same build tree. Warnings fail the check.

Both C++ checks include tests and skip vendored `third_party/` code.
Include new files with `git add -N path/to/file`. Report existing failures
separately.

Every `qml/*.qml` file ships in the app. For QML changes, configure a separate
build with `-DQT_QML_GENERATE_AOTSTATS=ON` and build `all_aotstats`. Reject
new uncompiled bindings. Test parsers with empty, malformed and truncated
input. Use existing sanitizer options when relevant.

Compare the same input on both revisions. Use a disposable VM for GUI,
authorization and transaction tests. Never run transactions on the host
or enter real passwords. Remove temporary authorization rules afterward.

## Tests

For manual builds, pass `-DBUILD_TESTING=ON` to CMake. Filter CTest with
`-L libpi`, `-L frontend` or an exact name.

```sh
cmake --build build/check --target test-pi-json
ctest --test-dir build/check -R '^pi-json$' --output-on-failure --no-tests=error
```

CMake discovers new suites on the next build. Use `libpi/tests/unit-<name>.cpp`
for libpi and `tests/test_<name>.cpp` for the frontend. Their CTest names are
`pi-<name>` and `<name>`. Prefix the CTest name with `test-` to build it.
Frontend tests link the app's static QML module with a separate helper
lookup. QtTest supplies its own main. For doctest, just define the cases.

## Sending a patch

Follow the [C++ and QML conventions](AGENTS.md#c26-and-qml). Check libpi,
Qt, libalpm and `src/process.hpp` before adding helpers. Extend an existing
model, scanner or client where practical. Comment only on hidden constraints.

Keep commits focused and buildable, e.g.
`libpi: share string access for JSON values`. Separate unrelated cleanup,
formatting and dependency changes.
Review every hunk, including AI-assisted changes. Explain the problem and
what you reused or removed.

For performance changes, follow the
[benchmark rules](ai/skills/code-review/SKILL.md#performance-changes).

Report commands, test counts, results and gaps. Keep the patch in draft
if any required check fails, is skipped or cannot run.

## Theme translations

List packaged theme name and hint IDs in [theme-ids.ts](i18n/theme-ids.ts)
and run `cmake --build build/check --target update_translations`. Keep the
ID as the source, e.g. `theme.classic.hint`, so missing translations fall
back to the JSON. Review translations when the English wording changes.
