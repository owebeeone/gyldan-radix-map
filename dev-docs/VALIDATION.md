# Radix-map implementation validation

16 November 2026. The header-only implementation retains the inspected
macOS probe's radix traversal, top-down copying/growth and retained nodes.
It uses current base/store APIs, with selected differences in [API.md](API.md).
The scratch tree was not mirrored or used as a build destination.

## GCI platform results

The same captured working-source bundle ran concurrently on all seven targets,
in both Debug and Release, followed by installation. **Every required check
passed.** There are 44 registered CTest checks per configuration: Clang/MSVC
run all 44; GCC runs 43 and explicitly skips one compiler capability check.

| Target | Actual compiler/architecture | Result in each configuration |
| --- | --- | --- |
| rpi | GCC 14.2.0, native ARM64 Debian | 43 passed, 1 capability skip |
| win11-x64-ntfs | MSVC 19.44.35228.0, Windows 11 x64 | 44 passed |
| win10-x64-ntfs | MSVC 19.33.31630.0, Windows 10 x64 | 44 passed |
| macos-arm | Apple Clang 21.0.0.21000099, native ARM64 | 44 passed |
| macos-x86 | Same Apple Clang, x86_64 under Rosetta | 44 passed |
| wsl-gcc | GCC 14.3.0, WSL x86_64 | 43 passed, 1 capability skip |
| wsl-clang | Clang 18.1.8, WSL x86_64 | 44 passed |

The win11-x64-ntfs aliases select x64, not 32-bit Windows. Rosetta is not a separate
physical Intel Mac. Controller evidence:
`~/.gci/runs/20261116-235220-0o7_56kt/summary.json` and per-platform logs.
Combined source manifest:
`2b56bbe9961b2f961c86307b2f0729a30a6230d4c96925077debfcf5cc05549a`.

Clang ASan/UBSan passed all 44 checks, including consumers and concurrent
snapshot traversal:
`~/.gci/runs/20261116-235220-04mkq4__/summary.json`, same source manifest.
Documentation added after a run naturally changes a later manifest.

## What the checks cover

- The exported model suite on PlainStore, TestStore and the allocation-only
  SharedStore: height boundaries through UINT64_MAX, seeded random changes
  across 18 transactions, every retained snapshot, independent maps from one
  published root, abandonment and retained empty nodes.
- Explicit zero/null values, variable-size fixed byte references, copied
  references on a copying store, lawful reference-bearing node/owner cloning
  and zero-filled stored-root reloads.
- Exact path-copy counts, off-path subtree sharing, repeated own-node writes
  without extra allocation, equal working roots and absent removal without
  store creation/write requests.
- 10,000 successful full-height lookups without allocation, and one node read
  per visited level. Callback exceptions propagate.
- Every creation failure in the tested growth/update and removal paths;
  earlier own-node edits remain visible after failure and retry succeeds in
  the same transaction. Reference preparation failure leaves owned bytes intact.
- Widths 2/4/64/128/512, exhaustive eight-bit keys, a 64-level two-way path,
  multiword presence bitmaps, partial top digits and named level/width faults.
- Short/non-node allocations rejected before body access on all three worlds;
  malformed root height/nullness/top level on all worlds; corrupt node kind,
  level, entry size, stamp, unused presence bits and illegal top digits.
- Canonical metadata/presence/root bytes, deterministic logical images,
  caller padding preservation, nondefault-constructible plain values and
  zero absent slots despite nonzero constructor defaults.
- Concurrent published traversal during repeated writer publication on all
  three worlds. Closed writers and foreign roots are not hidden by empty or
  out-of-range shortcuts.
- Every public header compiled alone; shared lexical source checks; independent
  installed and add-subdirectory consumers with multiple translation units.
- A separate build asserts that it acquires no gyldan-testing target, then
  runs all nine world/model cases with base/store and external GoogleTest only.

## Compiler capability limit

GCC 14 rejects std::bit_cast returning a trivially-copyable class whose copy
and move constructors are both deleted. CMake performs a real compile check;
on GCC the explicit Capability.ImmovableBitCast case is skipped and reported.
The corresponding map test passes on the tested Clang/MSVC compilers. The
ordinary plain-value tests, including deleted default construction, still run
on every target. No C++ preprocessor conditional or narrower common HeldValue
concept hides this compiler difference.

## Store preparation correction

Radix's caller-padding test required prepared plain assignments to capture
object bytes rather than invoke a language-level value copy that can discard
padding. Reference captures retain runtime ownership as before. A regression
also changes the source after preparation and moves the token before install.

The updated store suite passed 54 checks in both configurations on all seven
targets: `~/.gci/runs/20261116-232957-7cxuipqo/summary.json`, manifest
`7410289529e412fc0f69e6596a9e4bc8e4ee40b6c2a5a00dc2bce4167cb5b81f`.
Clang ASan/UBSan passed the same 54 checks in
`~/.gci/runs/20261116-234314-4p34d8me/summary.json`, same manifest.

## Boundaries

This is generic in-memory/provider-contract validation. A real generations
segment-rollover/sealing fixture awaits that provider; no file durability,
cross-process publication, reclamation or performance benchmark is claimed.
Mutable-root branching and callback alias escape remain caller preconditions.
The lexical checker is not a semantic proof. GitHub Actions was neither
triggered nor inspected; these runs used GCI.
