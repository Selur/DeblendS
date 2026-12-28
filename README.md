# DeblendS

Plugin for VapourSynth (API 4) and AviSynth+ (3.7.5 or newer) that removes blended frames, as they are left behind by bad frame rate conversions and blend
deinterlacing. It follows the detection of sRestore: it measures how blended every frame is, follows the rhythm of the
blends and shows clear frames instead.

Both hosts use the same file and decide alike.

## Installation

The [releases](https://github.com/Selur/DeblendS/releases) have builds for Windows x64, Linux x86_64 (glibc 2.28 or newer)
and macOS arm64 (11 or newer). On x86 the plugin runs on any 64 bit processor and uses up to AVX-512 where it is there.

| File | For | How |
|---|---|---|
| `DeblendS-<version>-<system>.zip` | AviSynth+ (tested on Windows only), or VapourSynth installed by hand | copy `DeblendS.dll` (`libDeblendS.so`, `libDeblendS.dylib`) into the plugin folder that is loaded automatically, or load it with `LoadPlugin` |
| `vapoursynth_deblends-<version>-...whl` | VapourSynth from PyPI | `pip install <file>`: the plugin goes into `vapoursynth/plugins` of the Python package and is loaded automatically |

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
| `clip` | required | YUV or Gray, 8 to 16 bit integer or 32 bit float (`pp0` to `pp3`: integer only), progressive, at least 5 frames |
| `dclip` | `clip` | clip that is only used for the detection, for example a denoised version; use spatial denoisers only, temporal ones remove what the detection looks for. As many frames as `clip`, any size |
| `interp` | none | clip whose frame n lies half way between the frames n-1 and n+1 of `clip`; shown in place of blends that would otherwise remain |
| `omode` | `"6"` | `"6"`: follow the cadence and reduce the rate to `fpsnum`/`fpsden`. The others keep the rate and replace a blend: `"1"` by the previous frame, `"2"` by the next, `"3"` by the more similar one, `"4"` by the clearer one, `"5"` also handles double blends. `"pp0"` to `"pp3"` rebuild blends from the frames around them, without a mask, by a difference mask, by a blend mask and by both |
| `mode` | 2 | 0, 1: choose frames only; 2: also use duplicates; 3: also merge near duplicates; 4: both. Negative: chroma takes part in the detection, where the detection clip has any |
| `thresh` | 16.0 | detection threshold, lower is more sensitive |
| `bsize` | 32 | size of the detection pictures, 8 to 256. A calibration value: larger is not more sensitive |
| `fpsnum`, `fpsden` | next common rate below that of the clip, 1 | target rate for `omode="6"`. `fpsden` counts only together with `fpsnum`. A rate above that of the clip or below a fifth of it leaves the clip as it is |
| `denoise` | 0 (`false`) | 1 (`true`): clean the detection clip with RemoveGrain 2 and 12 |
| `statsfile` | none | file for the measurements. It is written once the whole clip has been processed and used from then on, also with other values of `omode` 1 to 6, `thresh`, `fpsnum` and a `mode` of the same sign. A file that does not fit the clip is replaced. A path that cannot be written is an error. Both hosts can use the same file |
| `show` | 0 (`false`) | 1 (`true`): write the decision into the picture, see [Tuning](#tuning) |
| `opt` | -1 | instruction set, for tests: -1 automatic, 0 C++, 1 SSE2 or NEON, 2 SSE4.1, 3 AVX, 4 AVX2, 5 AVX-512. The result is always the same |

Frames can be requested in any order and are always the same as in a run from the start. With `omode` 1 to 5 and `pp0` to
`pp3` a decision depends on the last few frames only. With `omode="6"` it also depends on the place in the rhythm of the
blends, which is carried on from frame to frame. After a jump the filter therefore measures a run-up, usually one or a few
hundred frames, until only one place is possible. Where long stretches show no blends the run-up is longer, at worst it
starts at the first frame. A statistics file avoids the measuring altogether.

AviSynth+: `DeblendS` can be used with `Prefetch` (`MT_NICE_FILTER`).

Frame properties: `DeblendTarget` (source frame), `DeblendUseMec` (mean of it and the next one), `DeblendIsBlend` (the
shown frame is a blend), `DeblendUsePP` (rebuilt), `DeblendThr`, and the measurements of the frame the decision is made
for: `DeblendBlendMin`, `DeblendBlendMax`, `DeblendDiffMax`, `DeblendMotion` (see [Tuning](#tuning)).

## Tuning

`show` writes the decision for every frame into the picture:

| Line | Meaning |
|---|---|
| `frame` | the source frame the decision is made for; with `omode="6"` some source frames are dropped |
| `omode` | the mode |
| `target` | the source frame that is shown, and its distance from `frame` |
| `blend` | the shown frame is still a blend |
| `mec` | the mean of the target and the frame after it is shown |
| `pp` | the frame was rebuilt |
| `thr` | the threshold in use |
| `min`, `max` | the blend measurement, around 128: the further `min` lies below it, the more the frame looks like a blend; the further `max` lies above it, the more it looks like a clear frame |
| `diff` | the difference to the next frame; movement below `thr` counts as standing still |
| `motion` | the mean movement over two frames; only measured for `omode="6"` or with a statistics file |

- **`thresh`**: step through blends that were missed with `show` and compare `diff` with `thr`: where `diff` stays below
  `thr` although the blend is plain to see, `thresh` is too high. Lower it for animation. Part of the detection is an average over the whole picture. In a drawing most of
  the picture stands still, which pulls that average down, so that blends are missed although they are easy to see. Live
  action with movement in the whole picture does not have this problem. Too low a value takes almost everything for a blend.
- **`bsize`**: leave it at 32 unless that gives a bad result. It shifts the balance between the measurements, it does not
  raise the sensitivity: larger values find more blends on some clips and fewer on others. A high resolution is no reason
  to raise it. 48 and 64 are worth a try, only a look at the result decides.
- **`mode`**: try 4 when 2 misses blends. Use a negative value when the blends are easier to see in the colours than in the
  brightness.
- **Noisy or blocky sources**: `denoise` helps against blocks, ringing and moderate grain. For heavy grain pass a clip from a
  stronger spatial denoiser as `dclip`. The output is never denoised.
- **`interp`**: motion-compensated frames work for live action and computer graphics with smooth movement. Leave it out for
  drawn animation, where the motion search is unreliable.

A frame half way between its neighbours for `interp`, in VapourSynth with MVTools:

```python
pairs = core.std.Interleave([clip[0] + clip[:-1], clip[1:] + clip[-1]])
sup = core.mv.Super(pairs, pel=2, hpad=16, vpad=16)
bwd = core.mv.Analyse(sup, isb=True, blksize=16, overlap=8)
fwd = core.mv.Analyse(sup, isb=False, blksize=16, overlap=8)
interp = core.mv.FlowInter(pairs, sup, bwd, fwd, time=50)[::2]
clip = core.deblends.DeblendS(clip, interp=interp, fpsnum=24000, fpsden=1001)
```

The same in AviSynth+ with MVTools2:

```
pairs = Interleave(clip.DuplicateFrame(0).Trim(0, clip.FrameCount-1), clip.DuplicateFrame(clip.FrameCount-1).Trim(1, 0))
sup = pairs.MSuper(pel=2, hpad=16, vpad=16)
bwd = sup.MAnalyse(isb=true, blksize=16, overlap=8)
fwd = sup.MAnalyse(isb=false, blksize=16, overlap=8)
interp = pairs.MFlowInter(sup, bwd, fwd, time=50).SelectEven()
DeblendS(clip, interp=interp, fpsnum=24000, fpsden=1001)
```

## Coming from sRestore

The detection is that of srestore 2.7e, so `omode`, `mode` and `thresh` mean the same and a call can be taken over:

| sRestore | DeblendS |
|---|---|
| `frate=23.976` | `fpsnum=24000, fpsden=1001`: the rate as a fraction |
| no `frate` | the next common rate below that of the clip, where sRestore assumes 25 from 59.94 and 23.976 from 50: better give the rate |
| `omode=6`, `omode="pp3"` | `omode="6"`, `omode="pp3"`: always a string |
| `mode`, `thresh`, `dclip` | unchanged |
| `speed`, `blocks` | gone. The detection works like sRestore without `speed`; the size of the detection pictures is `bsize` |
| `cache` | gone. Frames can be requested in any order |
| a denoised `dclip` | `denoise=1` for RemoveGrain, any other spatial denoiser still as `dclip` |

New are `interp`, `statsfile`, `show` and Gray input. The frames are not always the ones `Srestore.avsi` picks: single decisions
differ.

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
