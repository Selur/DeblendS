# Changes

## 1.2.0

- Gray input (Y in AviSynth+).
- `show` and the frame properties give the measurements a decision is made from: `DeblendBlendMin`, `DeblendBlendMax`,
  `DeblendDiffMax`, `DeblendMotion`.
- `statsfile`: a path that cannot be written is an error when the filter is created; a failure at the end only warns
  and no longer stops an AviSynth+ script at its last frame.
- `statsfile` in AviSynth+ scripts that are not UTF-8: the path is read in the code page of the system instead of
  ending in "Unhandled C++ exception".
- `dclip` must have as many frames as `clip`.

## 1.1.1

- `omode="6"` repeats fewer frames on progressive sources: the kept frames are rounded down, as `ChangeFPS` of
  AviSynth does.

## 1.1.0

- Frames can be requested in any order without measuring the clip from its first frame.
- The text of `show` is drawn by the plugin, the same in both hosts.

## 1.0.0

- First release: VapourSynth and AviSynth+ in one file, detection of sRestore, `omode` 1 to 6 and `pp0` to `pp3`,
  `dclip`, `interp`, `denoise`, `statsfile`, kernels up to AVX-512 and NEON.
