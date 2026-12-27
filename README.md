# DeblendS

Plugin for VapourSynth (API 4) and AviSynth+ (3.7.5 or newer) that removes blended frames, as they are left behind by bad frame rate conversions and blend
deinterlacing. It follows the detection of sRestore: it measures how blended every frame is, follows the rhythm of the
blends and shows clear frames instead.

Both hosts use the same file and decide alike.

```python
# VapourSynth
core.deblends.DeblendS(clip clip[, clip dclip, clip interp, string omode="6", int mode=2, float thresh=16.0, int bsize=32,
    int fpsnum, int fpsden=1, int denoise=0, string statsfile, int show=0, int opt=-1])

# AviSynth+
DeblendS(clip clip[, clip dclip, clip interp, string omode="6", int mode=2, float thresh=16.0, int bsize=32,
    int fpsnum, int fpsden=1, bool denoise=false, string statsfile, bool show=false, int opt=-1])
```

Example: 23.976 fps film that was blended to 59.94 fps

```python
clip = core.deblends.DeblendS(clip, fpsnum=24000, fpsden=1001)  # VapourSynth
DeblendS(fpsnum=24000, fpsden=1001)                             # AviSynth+
```

| Argument | Default | Meaning |
|---|---|---|
| `clip` | required | YUV, 8 to 16 bit integer or 32 bit float (`pp0` to `pp3`: integer only), progressive, at least 5 frames |
| `dclip` | `clip` | clip that is only used for the detection, for example a denoised version; use spatial denoisers only, temporal ones remove what the detection looks for |
| `interp` | none | clip whose frame n lies half way between the frames n-1 and n+1 of `clip`; shown in place of blends that would otherwise remain |
| `omode` | `"6"` | `"6"`: follow the cadence and reduce the rate to `fpsnum`/`fpsden`. The others keep the rate and replace a blend: `"1"` by the previous frame, `"2"` by the next, `"3"` by the more similar one, `"4"` by the clearer one, `"5"` also handles double blends. `"pp0"` to `"pp3"` rebuild blends from the frames around them, without a mask, by a difference mask, by a blend mask and by both |
| `mode` | 2 | 0, 1: choose frames only; 2: also use duplicates; 3: also merge near duplicates; 4: both. Negative: chroma takes part in the detection |
| `thresh` | 16.0 | detection threshold, lower is more sensitive |
| `bsize` | 32 | size of the detection pictures, 8 to 256. A calibration value: larger is not more sensitive |
| `fpsnum`, `fpsden` | next common rate below that of the clip, 1 | target rate for `omode="6"`. `fpsden` counts only together with `fpsnum`. A rate above that of the clip or below a fifth of it leaves the clip as it is |
| `denoise` | 0 (`false`) | 1 (`true`): clean the detection clip with RemoveGrain 2 and 12 |
| `statsfile` | none | file for the measurements. It is written once the whole clip has been processed and used from then on, also with other values of `omode` 1 to 6, `thresh`, `fpsnum` and a `mode` of the same sign. A file that does not fit the clip is replaced. Both hosts can use the same file |
| `show` | 0 (`false`) | 1 (`true`): write the decision into the picture |
| `opt` | -1 | instruction set, for tests: -1 automatic, 0 C++, 1 SSE2 or NEON, 2 SSE4.1, 3 AVX, 4 AVX2, 5 AVX-512. The result is always the same |

Frames can be requested in any order and are always the same as in a run from the start. With `omode` 1 to 5 and `pp0` to
`pp3` a decision depends on the last few frames only. With `omode="6"` it also depends on the place in the rhythm of the
blends, which is carried on from frame to frame. After a jump the filter therefore measures a run-up, usually one or a few
hundred frames, until only one place is possible. Where long stretches show no blends the run-up is longer, at worst it
starts at the first frame. A statistics file avoids the measuring altogether.

AviSynth+: `DeblendS` can be used with `Prefetch` (`MT_NICE_FILTER`).

Frame properties: `DeblendTarget` (source frame), `DeblendUseMec` (mean of it and the next one), `DeblendIsBlend` (the
shown frame is a blend), `DeblendUsePP` (rebuilt), `DeblendThr`.

## Building

```
meson setup build
ninja -C build
```

On Windows with Visual Studio add `--vsenv -Db_vscrt=mt` to the first line, or run `build.bat`. `pip install .` installs
the plugin into the plugin folder of the VapourSynth Python package.

## Credits and license

MIT, see [LICENSE](LICENSE). The decision logic follows sRestore for AviSynth in the version of
[havsfunc](https://github.com/HomeOfVapourSynthEvolution/havsfunc).
