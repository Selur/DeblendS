# Notes for Claude

Plugin for VapourSynth (API 4) and AviSynth+ (one file) that removes blended frames, a port of the Python script `deblendS.py` of
[VapoursynthScriptsInHybrid](https://github.com/Selur/VapoursynthScriptsInHybrid). MIT. User
documentation is `README.md`.

## Core (`src/core`, host independent)

- `cadence.*`: ratio `numr`/`denm` of the cadence detection, default target rate, decimation (kept frames rounded
  down like `ChangeFPS` in AviSynth, the positions of the cadence are only worked out for these; output length half to even;
  everything else rounds half away from zero).
- `decision.*`: `Decider` is the state machine of srestore 2.7e. `push()` takes in the statistics, `step()` decides from a
  `Position` (`offs`, `lpos`, `ldet`), the only thing that is carried on apart from the last 8 frames. `Timeline` gives the
  decisions in any order, always those of a run from frame 0, and says which statistics it needs. `resolve(n)` also needs
  the decision of the chosen frame, which can lie a few frames ahead.
- Start in the middle (`Timeline::meet()`): ranges of all possible positions are moved on and cut where the ends take
  different `Branches`; the run-up is over when one single value is left. This holds because every branch condition is
  monotonic in `offs`: keep it that way, add new branches to `Branches`, and run `test_core.py --only jumps`. Keep the
  order of the double products: one borderline case decided differently shifts the cadence of everything after it.
- `picture.*`: statistics, merge, rebuilding (`pp0`-`pp3`), RemoveGrain 2 + 12. Integer results equal the filters of the
  script: `std.Convolution` repeats edges and rounds half to even, RemoveGrain mirrors at the border,
  `std.MaskedMerge(first_plane=True)` scales its mask with a triangle filter, left aligned across and centred down,
  rounded after each pass (vertical first; 8 bit works on 16 bit in between).

- `detection.*`: `shrink()` makes the small 8 bit picture of a frame, `measure()` the four numbers of a frame from the
  small pictures n+2 .. n+5. Equal to the filter chain of the script in VapourSynth: point positions with the brackets of
  `positions()`, 14 bit weights with the rounding error carried on, 16 bit between the passes, the cheaper pass order
  (`acrossFirst()`), chroma left aligned, cubic (0, 1/2) for other subsamplings, conversion to 8 bit half to even.
- `overlay.*`: the text of `show`, drawn by the core so that both hosts show the same; the font has only the characters
  `describe()` uses. It ends with the statistics of the frame, which both hosts also set as frame properties.
- Gray: `Picture::planes` is 1, the hosts hand over only that plane, and chroma never takes part in the detection.
- `kernels*`, `ops_sse.hpp`, `cpu.cpp`: row loops over the operations `V` of an instruction set (C++, SSE2, SSE4.1, AVX,
  AVX2, AVX-512, NEON), one table per set, chosen at runtime (`opt`). The files are compiled with the flags of their set:
  nothing from the standard library in `kernels_impl.hpp`, or a shared inline function ends up in the program in its
  AVX version. AVX uses 128 bit operations, it has no wider integer ones.

## VapourSynth (`src/vs_plugin.cpp`)

- Internal nodes: `DeblendSSmall` holds the small picture of a frame, `DeblendSStats` packs its numbers into a frame of
  `sizeof(FrameStats)` bytes; both are calculated in parallel and cached by the core.
- `deblendGetFrame()`: `advance()` requests the statistics the `Timeline` asks for, `collect()` stores them
  under the mutex, then only the pictures that are shown are requested. Requesting again in
  `arAllFramesReady` is how `std.FrameEval` works, too.
- `src/statsfile.*`: written when the last statistics have arrived; `fits()` measures five frames again before use. A path that cannot
  be written is an error at creation (`canWriteStats()`); a failure later only warns. On
  Windows the path is read as UTF-8, else in the code page of the system (scripts of AviSynth+).

## AviSynth+ (`src/avs_plugin.cpp`)

- `GetFrame()` cannot request frames ahead: `choose()` measures what is missing one by one under the mutex, `Meter` keeps
  the last small pictures so that every source frame is read once. The last output frame finishes the statistics file.
- `setup.hpp`: checks and messages both hosts share. `formatKey()` gives VapourSynth's format number, so the statistics
  files are interchangeable.

## Deliberate differences to the script

- A detected position outside of the window (only seen at a fifth of the source rate) is limited to it. The script reads
  the wrong end of its list or fails.
- `pp1`-`pp3` divide exactly like cranexpr and std.Expr. akarin approximates the division and is up to one step lower.
- 0/0 in the blend mask (both candidates flat) is 0, as with akarin and cranexpr; std.Expr makes it the peak.

## Build and tests

- `build.bat`: MSVC, `build\DeblendS.dll` and `build\core_test.dll`; the core is compiled once (`core.lib`, in Meson the
  static library `core`). Always `/fp:precise`, elsewhere `-ffp-contract=off`.
- Meson for all systems; `pyproject.toml` builds the wheel. `.github/workflows/build.yml` builds and tests Windows x64,
  Linux x86_64 and macOS arm64 and publishes a release for `v*` tags. The version is in `meson.build` and
  `src/version.hpp`; never raise it or tag on your own initiative. A release needs its section in `CHANGELOG.md`: CI
  checks it and takes the release notes from there. The run of a tag cancels a run of the same commit that is still
  going; commits that only change `*.md` start none.
- `test/test_deblends.py`: self-contained, for CI: decisions and pictures of a generated clip against
  `test/expected.json`, the same on every system. Record again (`--record`) only after the other tests have passed.
- `test/kernels_test.cpp`: every row kernel of every instruction set against C++ (`meson test`, `build\kernels_test.exe`).
- `test/path_test.cpp`: the path of the statistics file as UTF-8 and in a code page (`widePath()`, Windows).
- `test/compare_hosts.py` (Windows): AviSynth+ through `avs2yuv64` against VapourSynth, frames and statistics files.
- `test/reference.py`: records or checks the results of the script on real clips and a synthetic one.
- `test/test_core.py --only jumps` needs neither the script nor VapourSynth and runs in CI.
- `test/test_core.py`: core against those records and against the script and the VapourSynth filters; everything must be
  identical. cranexpr 0.14 does not limit its results to the peak of 9 to 14 bit, the test does it.
- `test/test_plugin.py`: plugin against the script on real clips, access order, threads, statistics file, errors. Float
  input with `denoise` is left out: the last digit differs and can tip the conversion of the detection clip to 8 bit.
- Recorded results: `J:\tmp\claude\deblends\reference_floor` (`reference` holds those with the old rounding).
