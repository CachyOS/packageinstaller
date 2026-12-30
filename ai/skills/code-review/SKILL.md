---
name: code-review
description: Review and correct your changes before handing them off.
---

# Self-review

Review the full diff from the target branch's merge base, including staged,
unstaged and relevant new files. Check generated output against its source,
template or schema.

## Simplify

- Reduce production code without sacrificing clarity, behavior or performance.
  Exclude tests and docs from size comparisons.
- Search project and dependency APIs by capability. Check implementations
  and tests for errors, missing values and lifetimes. Reuse a match only
  when it simplifies the code and respects module boundaries.
- Trace copies and allocations. Borrow only while valid, move at last use
  and share ownership only when multiple owners must extend a lifetime.
- Extract type-independent logic from templates to avoid repeated
  instantiation. Keep compile-time definitions visible.
- Check time and space complexity across calls, container operations, scans,
  copies and allocations. Fix quadratic or worse behavior or justify it with
  real input bounds. Preserve order, duplicate handling and memory limits.

## Performance changes

- Commit reusable microbenchmarks before or alongside the optimization.
  Use stable case names and representative inputs at several sizes. Time
  production code. Keep validation and unrelated setup or teardown outside
  the timed loop.
- Reuse a Google Benchmark target or add an opt-in CMake target. Prevent
  dead-code elimination with `benchmark::DoNotOptimize` or
  `benchmark::ClobberMemory` where needed.
- Compare each performance commit with its parent. Apply any new benchmark
  alone to the parent. Repeat runs with identical hardware, inputs,
  toolchain and optimized build flags.

Paste matching **Before** and **After** Google Benchmark rows in each
performance commit body, including case names, time, CPU, units, iterations
and relevant counters. See this [userver commit][example].

Include build and run commands, settings, variance and regressions.
Without commit permission, include the benchmark in the patch and supply
the proposed commit body separately. Never invent measurements.

[example]: https://github.com/userver-framework/userver/commit/85be979486d94513a93d306d4ac54514ae06d74f

## Verify and resolve

- Trace a real input through callers, defaults, errors, cancellation and
  partial failure. Check for stale replies and repeated side effects on retry.
- Reuse fixtures for distinct cases. Confirm the regression fails before
  and passes after. Check for skipped suites and empty test selections.
- Fix defects introduced by the change. Recheck the diff and affected tests.
  Compare failures with the base under identical conditions.
- Report unresolved issues once per root cause, highest impact first.
  Give file and line, trigger, evidence, impact and expected behavior.
  Separate existing failures and unverified coverage. Skip speculation,
  style preferences and settled decisions unless new evidence changes them.
