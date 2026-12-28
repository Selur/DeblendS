"""Tests the plugin against deblendS.py and the results recorded by reference.py.

    python test_plugin.py --plugin build/DeblendS.dll --scripts DIR --plugins DLL... [--reference DIR] [--only PART...] [CLIP...]

CLIP is a video file or "synthetic" (default). Parts:
  output   every output frame, for omode, mode, thresh, bsize, denoise, interp, bit depth and rate
  access   random, backward and single thread access give the frames of a straight run
  file     statistics file: written, used, refused when it does not fit
  errors   wrong arguments, short clips
"""
import argparse
import gzip
import json
import os
import random
import sys
import tempfile

import vapoursynth as vs

core = vs.core
failures = 0


def report(name, wrong, detail=''):
    global failures
    failures += bool(wrong)
    print(f"{'FAIL' if wrong else 'ok  '} {name} {detail}".rstrip(), flush=True)


def rate_of(clip):
    # fractions, as both sides divide them the same way
    return (24000, 1001) if clip.fps_num / clip.fps_den > 24.5 else (clip.fps_num * 4, clip.fps_den * 5)


def both(script, clip, omode=6, mode=2, thresh=16, bsize=32, denoise=False, interp=None, rate=None):
    num, den = rate or rate_of(clip)
    if interp is not None:
        script.FramesBetween = lambda *a, **k: interp
    old = script.deblendS(clip, true_fps=num / den, omode=omode, mode=mode, thresh=thresh, bsize=bsize,
                          denoise='RemoveGrain' if denoise else None, optical_flow=interp is not None)
    extra = {'interp': interp} if interp is not None else {}
    new = core.deblends.DeblendS(clip, omode=str(omode), mode=mode, thresh=thresh, bsize=bsize, denoise=denoise, fpsnum=num, fpsden=den, **extra)
    return old, new


def test_output(ref, script, name, clip, reference):
    cases = [dict(omode=o, mode=m) for o in ref.OMODES for m in (2, -4)]
    cases += [dict(omode=o, mode=m, thresh=t, bsize=b) for o, m, t, b in ((6, 4, 8, 16), (6, -2, 32, 48), (5, 3, 8, 48), ('pp3', 1, 8, 16), (6, 0, 16, 9))]
    cases += [dict(omode=o, mode=m, denoise=True) for o, m in ((6, 2), (6, -4), (5, -2), ('pp2', 2))]
    cases += [dict(omode=o, interp=clip.std.Invert()) for o in (6, 1, 'pp3')]
    cases += [dict(omode=6, rate=r) for r in ((25, 1), (15, 1), (12, 1), (100, 1), (2, 1), (18700, 1000))]
    wrong, skipped = [], 0
    for depth, fmt in ((8, vs.YUV420P8), (10, vs.YUV420P10), (16, vs.YUV422P16), (32, vs.YUV444PS)):
        source = (clip[:180] if depth == 8 else clip[:120]).resize.Point(format=fmt)
        for case in cases if depth == 8 else cases[::3]:
            # float: no pp modes, and the last digit of the denoised picture differs, which can tip its conversion to 8 bit
            if depth == 32 and (str(case['omode']).startswith('pp') or 'denoise' in case):
                continue
            case = dict(case, interp=source.std.Invert()) if 'interp' in case else case
            old, new = both(script, source, **case)
            same_info = (old.num_frames, old.fps, old.format.id) == (new.num_frames, new.fps, new.format.id)
            got = ref.digest(new)
            try:
                expected = ref.digest(old)
            except vs.Error as e:
                if 'IndexError' not in str(e):
                    raise
                skipped += 1  # the script fails when the detected position leaves its window
                continue
            if not same_info or expected != got:
                wrong.append(f"{depth} bit {({k: v for k, v in case.items() if k != 'interp'})}{' interp' if 'interp' in case else ''}")
    report(f'output {name}', wrong, f'{skipped} cases skipped, the script fails ' * bool(skipped) + '; '.join(wrong[:4]))
    file = os.path.join(reference or '', os.path.basename(name) + '.json.gz')
    if reference and os.path.exists(file):
        with gzip.open(file, 'rt', encoding='utf-8') as f:
            pictures = json.load(f)['pictures']
        wrong, num, den = [], *rate_of(clip)
        for key, digest in pictures.items():
            depth, omode, mode = key.split('/')
            if omode in ('pp1', 'pp2', 'pp3'):  # recorded with akarin, whose division is not exact
                continue
            source = clip.resize.Point(format=vs.YUV420P8 if depth == '8' else vs.YUV420P10)
            if ref.digest(core.deblends.DeblendS(source, omode=omode, mode=int(mode), fpsnum=num, fpsden=den)) != digest:
                wrong.append(key)
        report(f'recorded pictures {name}', wrong, '; '.join(wrong[:4]))


def frames_in(ref, clip, order):
    import hashlib
    import numpy
    result = {}
    for n in order:
        with clip.get_frame(n) as f:
            result[n] = hashlib.md5(b''.join(numpy.asarray(f[p]).tobytes() for p in range(3))).hexdigest()
    return [result[n] for n in sorted(result)]


def test_access(ref, name, clip):
    for omode in ('6', '5', 'pp3'):
        def make():
            return core.deblends.DeblendS(clip, omode=omode, fpsnum=24000, fpsden=1001)
        straight = ref.digest(make())
        n = len(straight)
        shuffled = random.Random(3).sample(range(n), n)
        report(f'random access {name} omode {omode}', frames_in(ref, make(), shuffled) != straight)
        report(f'backward {name} omode {omode}', frames_in(ref, make(), range(n - 1, -1, -1)) != straight)
        threads = core.num_threads
        core.num_threads = 1
        report(f'one thread {name} omode {omode}', ref.digest(make()) != straight)
        core.num_threads = threads
        several = [ref.digest(make()) for _ in range(8)]
        report(f'repeated {name} omode {omode}', any(s != straight for s in several))


def test_file(ref, name, clip):
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as folder:
        path = os.path.join(folder, 'stätistics.bin')

        def make(source=clip, **kw):
            return core.deblends.DeblendS(source, statsfile=path, **kw)
        plain = {o: ref.digest(core.deblends.DeblendS(clip, omode=o)) for o in ('6', '5', '3')}
        first = make()
        report('file: not written before the clip is complete', os.path.exists(path))
        report('file: same frames while scanning', ref.digest(first) != plain['6'])
        report('file: written', not os.path.exists(path) or len(os.listdir(folder)) != 1, f'{os.path.getsize(path)} bytes')
        stamp = os.stat(path).st_mtime_ns
        report('file: same frames with other settings', any(ref.digest(make(omode=o)) != plain[o] for o in plain))
        report('file: used, not written again', os.stat(path).st_mtime_ns != stamp)
        ref.digest(make(bsize=16))
        report('file: replaced for another bsize', os.stat(path).st_mtime_ns == stamp)
        ref.digest(make())
        inverted = clip.std.Invert().std.Levels(gamma=2.0)
        report('file: refused for other pictures', ref.digest(make(inverted)) != ref.digest(core.deblends.DeblendS(inverted)))
        ref.digest(make())
        with open(path, 'r+b') as f:
            f.truncate(os.path.getsize(path) // 2)
        report('file: damaged one ignored', ref.digest(make()) != plain['6'])
        path = os.path.join(folder, 'missing', 'x.bin')
        try:
            make()
            report('file: folder missing is an error', True)
        except vs.Error as e:
            report('file: folder missing is an error', 'cannot write the statistics file' not in str(e))


def test_errors(ref, clip):
    def message(**kw):
        source = kw.pop('source', clip)
        try:
            core.deblends.DeblendS(source, **kw)
        except vs.Error as e:
            return str(e)
        return ''
    cases = {'omode': dict(omode='7'), 'omode pp': dict(omode='pp4'), 'mode': dict(mode=5), 'bsize': dict(bsize=4), 'denoise': dict(denoise=2),
             'fpsden': dict(fpsnum=24, fpsden=0), 'rgb': dict(source=clip.resize.Bicubic(format=vs.RGB24, matrix_in=1)), 'short': dict(source=clip[:4]),
             'float pp': dict(source=clip.resize.Point(format=vs.YUV420PS), omode='pp1'), 'interp size': dict(interp=clip.std.Crop(left=2)),
             'half float': dict(source=clip.resize.Point(format=vs.YUV420PH))}
    for name, kw in cases.items():
        text = message(**kw)
        report(f'error: {name}', not text.startswith('DeblendS: '), text)
    for frames in range(5, 12):
        for omode in ('6', '5', 'pp3'):
            c = core.deblends.DeblendS(clip[:frames], omode=omode, fpsnum=24)
            if len(ref.digest(c)) != c.num_frames:
                report(f'short clip {frames} {omode}', True)
    report('short clips', False)
    shown = core.deblends.DeblendS(clip, show=1)
    props = shown.get_frame(20).props
    report('show and properties', not {'DeblendTarget', 'DeblendUseMec', 'DeblendIsBlend', 'DeblendUsePP', 'DeblendThr'} <= set(props))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--plugin', required=True)
    parser.add_argument('--scripts', required=True, help='folder of deblendS.py and its modules')
    parser.add_argument('--plugins', nargs='*', default=[], help='plugins the script and the clips need')
    parser.add_argument('--reference', help='folder written by reference.py')
    parser.add_argument('--frames', type=int, default=300)
    parser.add_argument('--only', nargs='*', default=['output', 'access', 'file', 'errors'])
    parser.add_argument('--clips', nargs='*', default=['synthetic'])
    args = parser.parse_args()
    for plugin in [args.plugin, *args.plugins]:
        core.std.LoadPlugin(os.path.abspath(plugin))
    sys.path[:0] = [os.path.dirname(os.path.abspath(__file__)), os.path.abspath(args.scripts)]
    import deblendS
    import reference as ref
    # exact division; cranexpr 0.14 does not limit its results to the peak of 9 to 14 bit, hence the Limiter
    pp, get_expr = deblendS._build_pp_clip, deblendS.get_expr

    def exact(source, omode, tools=None):
        deblendS.get_expr = lambda tools=None: lambda clips, expr: core.cranexpr.Expr(clips, expr).std.Limiter()
        try:
            return pp(source, omode)
        finally:
            deblendS.get_expr = get_expr
    deblendS._build_pp_clip = exact
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as work:
        for name in args.clips:
            clip = ref.load(name, args.frames, work)
            if 'output' in args.only:
                test_output(ref, deblendS, name, clip, args.reference)
            if 'access' in args.only:
                test_access(ref, os.path.basename(name), clip)
        clip = ref.load('synthetic', 120, work)
        if 'file' in args.only:
            test_file(ref, 'synthetic', clip)
        if 'errors' in args.only:
            test_errors(ref, clip)
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
