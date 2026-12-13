# Performance branches

`rperf/<tag>` = an upstream Lean release tag plus a short stack of performance commits, one commit per change.
This is a personal fork, not an official Lean release.

## Rules

1. **Drop-in for the release.** The build reports the tag's commit as its githash (`src/perf-base-githash`), so the
   `.olean` files, Lake traces and Mathlib's cache made with the official release stay valid. `lean --version` shows
   the suffix, for example `4.37.0-rc1-perf.1`.
2. **Runtime and build changes only.** The C/C++ runtime, the interpreter, the allocator and compiler flags may change.
   The kernel, the elaborator, the `.olean` format and Lean sources (`src/Init`, `src/Lean`, ...) may not. Results must
   be identical to the release's; only speed changes.
3. **Parity before a release tag** (`<tag>-perf.N`): Lean's test suite, plus the same verdicts as the official release
   on a proof corpus (leanmr: the 1,000 Workbook proofs).

## Changes on rperf/v4.37.0-rc1

| Commit | Change | Evidence |
|---|---|---|
| build: report the base release's githash | rule 1 | `lean --githash` equals the official build's |
| runtime: scalar fast path in `lean_nat_gcd` | Euclid on two scalars, no GMP allocation | Graviton5: 311 → 405 proofs/s as a binary patch on the same commit |
| build: `LEAN_STDLIB_LEANC_FLAGS` | C flags for Lean's own libraries only, not embedded in `leanc` | lets a profile-guided build stay a drop-in (below) |

The gcd change is not needed from v4.38 on (lean4 #16240 reimplements big numbers in Lean, with a scalar gcd).

## Build

As the release does, with libuv 1.53.0 (Ubuntu 24.04's 1.48 lacks `UV_ENOEXEC`) built static from the official
tarball (SHA-256 in `.github/workflows/build-template.yml`), and clang:

```sh
cd build/deps/src && curl -fsSLO https://dist.libuv.org/dist/v1.53.0/libuv-v1.53.0-dist.tar.gz   # check the SHA-256
tar xf libuv-v1.53.0-dist.tar.gz && cd libuv-1.53.0
CC=clang ./configure --prefix="$PWD/../../libuv" --disable-shared --enable-static && make -j && make install
cd ../../../..
export CC=clang CXX=clang++ PKG_CONFIG_PATH=$PWD/build/deps/libuv/lib/pkgconfig
cmake --preset release -DLEAN_SPECIAL_VERSION_DESC=rc1-perf.1 -DLEAN_PLATFORM_TARGET=x86_64-unknown-linux-gnu
make -C build/release -j"$(nproc)"
build/release/stage1/bin/lean --githash   # must print the tag's commit
```

- `LEAN_PLATFORM_TARGET` must be the release's triple (`x86_64-unknown-linux-gnu`, `aarch64-unknown-linux-gnu`).
  Lake keys native objects (`Mathlib:shared`) on it. Ubuntu's clang says `x86_64-pc-linux-gnu`, and Lake then
  rebuilds them. `.olean` files are not affected.
- The build's own `.olean` files differ from the release's only in their 40-byte header (version string and stage0
  hash); the contents are identical. So a perf toolchain can also be assembled from the official release with
  `bin/lean`, `bin/lake` and `lib/lean/lib*.so` replaced by the build's. That keeps the release's exact `.olean`
  files, and its bundled clang for `leanc`.

### Profile-guided (PGO) build

Same source, built twice with clang. First with `-fprofile-generate`, then trained on a workload, then with
`-fprofile-use`. `LEAN_STDLIB_LEANC_FLAGS` takes the flags to Lean's own C (built by Lake). `LEAN_EXTRA_CXX_FLAGS`
takes them to the runtime, and `LEANC_OPTS` to the shared-library links. The `STAGE1_` prefix keeps them out of stage0:

```sh
F="-fprofile-generate=$PWD/build/pgo-raw"   # then: -fprofile-use=lean.profdata -Wno-profile-instr-unprofiled
                                            #       -Wno-profile-instr-out-of-date -Wno-profile-instr-missing
cmake --preset release -B build/gen -DLEAN_SPECIAL_VERSION_DESC=rc1-perf.1-pgo \
  -DLEAN_PLATFORM_TARGET=x86_64-unknown-linux-gnu "-DSTAGE1_LEAN_STDLIB_LEANC_FLAGS=$F" \
  "-DSTAGE1_LEAN_EXTRA_CXX_FLAGS=$F" "-DSTAGE1_LEANC_OPTS=$F" "-DSTAGE1_LEAN_EXTRA_LINKER_FLAGS=$F"
# train with LLVM_PROFILE_FILE=train/lean-%4m.profraw, then: llvm-profdata merge -o lean.profdata train/*.profraw
```

`LEANC_EXTRA_CC_FLAGS` would also reach Lake, but it is embedded in `leanc`, so user code (and Mathlib's native
objects) would be built with the flags too. leanmr's `research/lean-perf/pgo.sh` runs the whole thing.

## Checked (rperf/v4.37.0-rc1, 2026-12-13, x86_64)

- `lean --githash` prints `0b77e129...`, the same as the official release.
- Mathlib `c47f9ad` (v4.37.0-rc1) from `lake exe cache get`: the perf toolchain's `lake build --no-build Mathlib`
  finds all 18,293 targets up to date.
- Parity on 1,000 Workbook proofs (leanmr `research/lean-perf/parity.py`, 3 chunks, `lean -j1`, one pinned CPU each,
  import subtracted). The output is identical to the official release's, warnings included, and no proof fails:

| Mathlib | Official | perf.1 | Speedup |
|---|---:|---:|---:|
| interpreted (as `lake build` runs it) | 1,063.5 s | 944.6 s | 1.13× |
| native (`Mathlib:shared` loaded) | 431.9 s | 300.9 s | 1.44× |

- PGO build (`rc1-perf.1-pgo`), trained on Workbook proofs 1,000-1,299 (both modes; the parity set is the first
  1,000). Built with Ubuntu's clang 18.1.3, the plain build above with 18.1.8. Run against the plain build in one
  parity run each:

| Mathlib | perf.1 | perf.1-pgo | Speedup | Against the official release |
|---|---:|---:|---:|---:|
| interpreted | 945.7 s | 814.3 s | 1.16× | 1.31× |
| native | 309.4 s | 251.5 s | 1.23× | 1.72× |

  Output identical, no failing proofs. `lake build --no-build` finds `Mathlib` (18,293) and `Mathlib:shared`
  (27,495) up to date, and `leanc --print-cflags` matches the release's. The plain build's times repeat the first
  parity run's within 3%. The last column divides that first run's official times by these.
  Not yet measured: workloads unlike the training proofs (for example `lake build` of Mathlib itself).

## Moving to a new tag

`git rebase --onto <new tag> <old tag> rperf/<old tag>` on a new branch `rperf/<new tag>`. Then update
`src/perf-base-githash` to the new tag's commit, and drop the changes upstream has absorbed.
