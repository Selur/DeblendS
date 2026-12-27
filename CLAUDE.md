# Notes for Claude

VapourSynth plugin (API 4) that removes blended frames, a port of the Python script `deblendS.py` of
[VapoursynthScriptsInHybrid](https://github.com/Selur/VapoursynthScriptsInHybrid). MIT. User
documentation is `README.md`.

## Core (`src/core`, host independent)

- `cadence.*`: ratio `numr`/`denm` of the cadence detection, default target rate, decimation (kept frames as `ChangeFPS`:
  half to even; everything else rounds half away from zero).
- `decision.*`: `Decider` is the state machine of srestore 2.7e, one call per frame, strictly in order. `Timeline` keeps
  all decisions; `resolve(n)` also needs the decision of the chosen frame, which can lie a few frames ahead. Keep the
  order of the double products: one borderline case decided differently shifts the cadence of everything after it.
- `picture.*`: statistics, merge, rebuilding (`pp0`-`pp3`), RemoveGrain 2 + 12. Integer results equal the filters of the
  script: `std.Convolution` repeats edges and rounds half to even, RemoveGrain mirrors at the border,
  `std.MaskedMerge(first_plane=True)` scales its mask with a triangle filter, left aligned across and centred down,
  rounded after each pass (vertical first; 8 bit works on 16 bit in between).

  Loops are written for auto-vectorization (`/Qvec-report:2`): `__restrict` outputs, local widths, by-value `low`/`high`.

## Plugin (`src/vs_plugin.cpp`)

- `statistics()` chains core filters (`invoke`) to the small detection pictures; the internal node `DeblendSStats` packs
  the four numbers of a frame into a frame of `sizeof(FrameStats)` bytes, calculated in parallel and cached by the core.
- `deblendGetFrame()`: `advance()` requests missing statistics in blocks (`kScanBlock`), `collect()` feeds them to the
  `Timeline` in order under the mutex, then only the pictures that are shown are requested. Requesting again in
  `arAllFramesReady` is how `std.FrameEval` works, too.
- `src/statsfile.*`: written when the last statistics have arrived; `fits()` measures five frames again before use.

## Deliberate differences to the script

- A detected position outside of the window (only seen at a fifth of the source rate) is limited to it. The script reads
  the wrong end of its list or fails.
- `pp1`-`pp3` divide exactly like cranexpr and std.Expr. akarin approximates the division and is up to one step lower.
- 0/0 in the blend mask (both candidates flat) is 0, as with akarin and cranexpr; std.Expr makes it the peak.

## Build and tests

- `build.bat`: MSVC, `build\DeblendS.dll` and `build\core_test.dll`. Always `/fp:precise`, elsewhere `-ffp-contract=off`.
- Meson for all systems; `pyproject.toml` builds the wheel. `.github/workflows/build.yml` builds and tests Windows x64,
  Linux x86_64 and macOS arm64 and publishes a release for `v*` tags. The version is in `meson.build` and
  `src/version.hpp`; never raise it or tag on your own initiative.
- `test/test_deblends.py`: self-contained, for CI: decisions and pictures of a generated clip against
  `test/expected.json`, the same on every system. Record again (`--record`) only after the other tests have passed.
- `test/reference.py`: records or checks the results of the script on real clips and a synthetic one.
- `test/test_core.py`: core against those records and against the script and the VapourSynth filters; everything must be
  identical. cranexpr 0.14 does not limit its results to the peak of 9 to 14 bit, the test does it.
- `test/test_plugin.py`: plugin against the script on real clips, access order, threads, statistics file, errors. Float
  input with `denoise` is left out: the last digit differs and can tip the conversion of the detection clip to 8 bit.
- Recorded results: `J:\tmp\claude\deblends\reference`.
