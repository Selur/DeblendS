"""Tests the core library against deblendS.py and the results recorded by reference.py.

    python test_core.py --lib build/core_test.dll --scripts DIR --plugins DLL... [--reference DIR] [--only PART...]
    python test_core.py --lib build/core_test.dll --only jumps

Everything is expected to be identical. Parts: reference, decisions, jumps, cadence, pictures, small. The jumps need
neither the script nor VapourSynth.
"""
import argparse
import ctypes
import glob
import gzip
import hashlib
import json
import os
import random
import sys

import numpy

try:
    import vapoursynth as vs
    core = vs.core
except ImportError:
    vs = core = None
c_double, c_int, c_i64, c_void = ctypes.c_double, ctypes.c_int, ctypes.c_int64, ctypes.c_void_p
failures = 0


def report(name, wrong, total, detail=''):
    global failures
    failures += bool(wrong)
    print(f"{'FAIL' if wrong else 'ok  '} {name}: {wrong} of {total} differ {detail}".rstrip(), flush=True)


def load(path):
    lib = ctypes.CDLL(os.path.abspath(path))
    lib.t_decide.argtypes = [c_void, c_int, c_i64, c_i64, c_double, c_int, c_int, c_int, c_double, c_void]
    lib.t_cadence.argtypes = [c_i64, c_i64, c_double, c_int, c_int, c_void, c_void, c_void]
    lib.t_minmax.argtypes = [c_void, ctypes.c_ssize_t, c_int, c_int, c_void]
    lib.t_motion.argtypes = [c_void, c_void, ctypes.c_ssize_t, c_int, c_int]
    lib.t_motion.restype = c_double
    lib.t_merge.argtypes = [c_void] * 3 + [ctypes.c_ssize_t, c_int, c_int, c_int]
    lib.t_denoise.argtypes = [c_void] * 2 + [ctypes.c_ssize_t, c_int, c_int, c_int]
    lib.t_rebuild.argtypes = [c_int] * 6 + [c_void, c_void]
    lib.t_kernels.restype = ctypes.c_char_p
    lib.t_jump.argtypes = [c_void, c_int, c_i64, c_i64, c_double, c_int, c_int, c_int, c_double, c_void, c_int, c_void, c_void, c_void]
    lib.t_jump.restype = None
    return lib


def decide(lib, stats, fps, target, omode, mode, thresh):
    stats = numpy.ascontiguousarray(stats, numpy.float64)
    out = numpy.zeros((len(stats), 4), numpy.int32)
    pp = isinstance(omode, str)
    done = lib.t_decide(stats.ctypes.data, len(stats), fps[0], fps[1], target, 0 if pp else omode, int(pp), mode, thresh, out.ctypes.data)
    return out[:done]


def test_reference(lib, script, folder):
    """Decisions from the recorded statistics, every combination of settings."""
    for file in sorted(glob.glob(os.path.join(folder, '*.json.gz'))):
        with gzip.open(file, 'rt', encoding='utf-8') as f:
            ref = json.load(f)
        columns, wrong = {}, []
        for key, nodes in ref['stats'].items():
            pick = [[c[min(n, len(c) - 1)] for n in range(ref['frames'])] for c in nodes]
            motion = [v[2] * 255.0 + script._MAGIC_OFFSET for v in pick[2]] if len(pick) > 2 else [1.0] * ref['frames']
            columns[key] = numpy.array([[b[0], b[1], d[1], m] for b, d, m in zip(pick[0], pick[1], motion)], numpy.float64)
        for name, digest in ref['decisions'].items():
            omode, mode, thresh, bsize, denoise = name.split('/')
            kind = 'pp' if omode.startswith('pp') else 'motion' if omode == '6' else 'plain'
            omode = omode if kind == 'pp' else int(omode)
            rows = decide(lib, columns[f"{'chroma' if int(mode) < 0 else 'luma'}/{bsize}/{kind}/{denoise}"], ref['fps'], ref['true_fps'],
                          omode, int(mode), float(thresh)).tolist()
            if hashlib.sha256(json.dumps(rows).encode()).hexdigest() != digest:
                wrong.append(name)
        report('reference ' + os.path.basename(file)[:-8], len(wrong), len(ref['decisions']), ', '.join(wrong[:3]))


def script_cadence(script, engines, fps, target, omode, frames=60):
    clip = core.std.BlankClip(width=64, height=64, format=vs.YUV420P8, length=frames, fpsnum=fps[0], fpsden=fps[1])
    out = script.deblendS(clip, true_fps=target, omode=omode)
    engine = engines.pop()
    return engine._frfac, engine._numr, engine._denm, out


def capture(script):
    engines = []

    class Engine(script.Engine):
        def __init__(self, **kwargs):
            super().__init__(**kwargs)
            engines.append(self)
    script.Engine = Engine
    return engines


RATES = [(24000, 1001), (24, 1), (25, 1), (30000, 1001), (30, 1), (50, 1), (60000, 1001), (60, 1), (15, 1), (120, 1), (29970, 1000)]


def test_decisions(lib, script):
    """Random statistics that provoke every branch, against the script's own state machine."""
    rng, engines, wrong, runs, used, outside = random.Random(7), capture(script), [], 1500, 0, 0
    for run in range(runs):
        omode, mode, thresh = rng.choice([1, 2, 3, 4, 5, 6, 6, 6, 'pp0']), rng.randint(-4, 4), rng.choice([4, 8, 16, -16, 32, 60])
        fps = rng.choice(RATES)
        target = rng.choice([24000 / 1001, 24.0, 25.0, 12.0, 15.0, 30000 / 1001, 18.7])
        frfac, numr, denm, _ = script_cadence(script, engines, fps, target, omode)
        top, still, stats = rng.choice([20, 60, 120]), rng.random() * 0.6, []
        for _ in range(200):
            if rng.random() < still:
                stats.append([128 - rng.randint(0, 2), 128 + rng.randint(0, 2), rng.randint(0, 3), rng.random() * 0.3 + 1 / 64])
            else:
                stats.append([128 - rng.randint(0, top), 128 + rng.randint(0, min(top, 127)), rng.randint(0, 2 * top), rng.random() * top / 2 + 1 / 64])
        pp, state, raw = isinstance(omode, str), script._initial_state(), []
        try:
            for n, s in enumerate(stats):
                raw.append(script._compute_decision(n, script.RawStats(*s), state, frfac, numr, denm, abs(thresh) + 0.01, mode, omode, pp))
                # the script cannot handle a position outside of its window: too high fails, too low reads from the wrong end
                if state['lpos'] < -2:
                    raise IndexError
        except IndexError:
            outside += 1
            continue
        used += 1
        expected = []
        for t, merge, _, rebuild in raw:
            t = max(0, min(t, len(raw) - 1))
            expected.append([t, int(merge), int(raw[t][2]), int(rebuild)])
        got = decide(lib, stats, fps, target, omode, mode, thresh).tolist()
        if got != expected:
            first = next((i for i, (a, b) in enumerate(zip(got, expected)) if a != b), len(got))
            wrong.append(f'{omode}/{mode}/{thresh} {fps} -> {target:.3f} frame {first}')
    report('decisions on random statistics', len(wrong), used, f'({outside} runs outside of the window skipped) ' + '; '.join(wrong[:3]))


def jump(lib, stats, fps, target, omode, mode, thresh, order):
    stats = numpy.ascontiguousarray(stats, numpy.float64)
    order = numpy.asarray(order, numpy.int32)
    out, needed, reach = numpy.zeros((len(order), 4), numpy.int32), numpy.zeros(len(order), numpy.int32), c_double()
    pp = isinstance(omode, str)
    lib.t_jump(stats.ctypes.data, len(stats), fps[0], fps[1], target, 0 if pp else omode, int(pp), mode, thresh, order.ctypes.data, len(order),
               out.ctypes.data, needed.ctypes.data, ctypes.byref(reach))
    return out, needed, reach.value


def long_statistics(rng, frames):
    """Stretches of a blend rhythm, noise and still pictures, as a long clip has them."""
    rows = []
    while len(rows) < frames:
        kind, length = rng.choice(['rhythm', 'rhythm', 'rhythm', 'noise', 'still', 'faint']), rng.choice([20, 60, 200, 700])
        cycle, phase, top = rng.choice([2, 3, 4, 5]), rng.randrange(5), rng.choice([15, 40, 100])
        for n in range(length):
            if kind == 'still':
                rows.append([128, 128, 0, 1 / 64])
            elif kind == 'noise':
                rows.append([128 - rng.randint(0, top), 128 + rng.randint(0, top), rng.randint(0, 2 * top), rng.random() * top / 2 + 1 / 64])
            else:
                blend = (n + phase) % cycle == 0
                low, high = (top, top // 6) if blend else (top // 8, top)
                if kind == 'faint':
                    low, high = low // 6, high // 6
                rows.append([128 - low - rng.randint(0, 3), min(255, 128 + high + rng.randint(0, 3)), top + rng.randint(0, 9), (3 if blend else 7) + rng.random() + 1 / 64])
    return numpy.array(rows[:frames], numpy.float64)


def test_jumps(lib, script):
    """Decisions in any order equal those of a run from frame 0 on."""
    rng, wrong, total, most, shares = random.Random(11), [], 0, 0.0, []
    for run in range(400):
        frames = rng.choice([700, 3000, 12000])
        stats = long_statistics(rng, frames)
        omode, mode, thresh = rng.choice([6, 6, 6, 6, 6, 1, 3, 5, 'pp0']), rng.randint(-4, 4), rng.choice([4, 8, 16, 16, 32])
        fps = rng.choice(RATES)
        target = rng.choice([24000 / 1001, 24.0, 25.0, 12.0, 15.0, 30000 / 1001, 18.7])
        full = decide(lib, stats, fps, target, omode, mode, thresh)
        order = [rng.randrange(frames) for _ in range(40)]
        for start in rng.sample(range(frames - 60), 3):  # playing on after a jump
            order += range(start, start + 50)
        got, needed, reach = jump(lib, stats, fps, target, omode, mode, thresh, order)
        most = max(most, reach)
        total += len(order)
        bad = [n for n, g in zip(order, got.tolist()) if g != full[n].tolist()]
        if bad:
            wrong.append(f'run {run} {omode}/{mode}/{thresh} {fps} -> {target:.3f} frames {bad[:3]} of {frames}')
        if omode == 6 and frames == 12000:
            shares.append(needed[0] / (order[0] + 1))
    shares.sort()
    report('jumps on long random statistics', len(wrong), total, f'(largest offs {most:.1f} denm; first jump measured {shares[len(shares) // 2]:.0%} of the frames before it, median) ' + '; '.join(wrong[:3]))


def test_cadence(lib, script):
    """Ratio, output length, output rate and the kept frames."""
    engines, wrong, total = capture(script), [], 0
    for fps in RATES:
        for target in [None, 24000 / 1001, 23.976, 24.0, 25.0, 12.5, 15.0, 30000 / 1001, 29.97, 50.0, 5.0, 100.0]:
            for omode in (6, 5):
                total += 1
                frfac, numr, denm, out = script_cadence(script, engines, fps, target, omode, 997)
                res, sources, ratio = numpy.zeros(5, numpy.int64), numpy.zeros(997, numpy.int32), c_double()
                lib.t_cadence(fps[0], fps[1], target or 0.0, omode == 6, 997, res.ctypes.data, sources.ctypes.data, ctypes.byref(ratio))
                g = [ratio.value, *res[:3].tolist(), res[3] * out.fps.denominator == res[4] * out.fps.numerator]
                if g != [frfac, numr, denm, out.num_frames, True]:
                    wrong.append(f'{fps} -> {target} omode {omode}: {g} instead of {[frfac, numr, denm, out.num_frames]}')
                    continue
                factor = (out.fps_num / out.fps_den) * (fps[1] / fps[0]) if numr != denm else 1.0
                if sources[:out.num_frames].tolist() != [min(n * denm // numr, 996) for n in range(out.num_frames)]:
                    wrong.append(f'{fps} -> {target}: kept frames')
    report('cadence and decimation', len(wrong), total, '; '.join(wrong[:3]))


def pictures(rng, fmt, width, height, frames):
    """Noise, moving gradients with blends, flat areas and extreme values."""
    peak = (1 << fmt.bits_per_sample) - 1
    kind = numpy.uint8 if fmt.bits_per_sample == 8 else numpy.uint16
    result = []
    for n in range(frames):
        planes = []
        for p in range(3):
            w, h = (width >> fmt.subsampling_w, height >> fmt.subsampling_h) if p else (width, height)
            ys, xs = numpy.mgrid[0:h, 0:w]
            a = (numpy.sin((xs + 7 * n) / 9) * numpy.cos((ys + 3 * n) / 7) * 0.45 + 0.5) * peak
            a[: h // 4] += rng.normal(0, peak / 40, (h // 4, w))
            a[h // 4: h // 2, : w // 2] = rng.integers(0, peak + 1, (h // 2 - h // 4, w // 2))
            a[h // 2: h // 2 + h // 8] = peak * 0.4
            a[-h // 8:, -w // 3:] = rng.choice([0, peak], a[-h // 8:, -w // 3:].shape)
            planes.append(numpy.clip(numpy.rint(a), 0, peak).astype(kind))
        result.append(planes)
    return result


def to_clip(frames, fmt):
    blank = core.std.BlankClip(width=frames[0][0].shape[1], height=frames[0][0].shape[0], format=fmt.id, length=len(frames))

    def fill(n, f):
        out = f.copy()
        for p in range(fmt.num_planes):
            numpy.copyto(numpy.asarray(out[p]), frames[n][p])
        return out
    return core.std.ModifyFrame(blank, blank, fill)


def test_pictures(lib, script):
    """pp0 to pp3 against the filter chain of the script. cranexpr divides exactly; akarin approximates and is up to one step lower.

    cranexpr 0.14 does not limit its results to the peak of 9 to 14 bit, hence the Limiter.
    """
    script.get_expr = lambda tools=None: lambda clips, expr: core.cranexpr.Expr(clips, expr).std.Limiter()
    rng = numpy.random.default_rng(5)
    for name, fmt in [(f'YUV{s}P{b}', core.get_video_format(getattr(vs, f'YUV{s}P{b}'))) for s in ('420', '422', '444', '440', '411', '410')
                      for b in (8, 10, 16) if hasattr(vs, f'YUV{s}P{b}')]:
        frames = pictures(rng, fmt, 336, 224, 7)
        clip = to_clip(frames, fmt)
        for variant in range(4):
            made = script._build_pp_clip(clip, f'pp{variant}')
            wrong = total = most = 0
            for n in range(len(frames)):
                around = [frames[min(max(i, 0), len(frames) - 1)] for i in (n - 1, n, n + 1, n + 2)]
                out = [numpy.zeros_like(p) for p in frames[n]]
                ins = (c_void * 12)(*[p.ctypes.data for f in around for p in f])
                outs = (c_void * 3)(*[p.ctypes.data for p in out])
                lib.t_rebuild(variant, 336, 224, fmt.bits_per_sample, fmt.subsampling_w, fmt.subsampling_h, ins, outs)
                with made.get_frame(min(n, made.num_frames - 1)) as f:
                    for p in range(3):
                        d = numpy.abs(numpy.asarray(f[p]).astype(int) - out[p])
                        wrong, total, most = wrong + int((d > 0).sum()), total + d.size, max(most, int(d.max()))
            report(f'pp{variant} {name}', wrong, total, f'max {most}')


def test_small(lib, script):
    """Merging, RemoveGrain and the frame statistics."""
    rng = numpy.random.default_rng(9)
    for fmt in (vs.GRAY8, vs.GRAY10, vs.GRAY16, vs.GRAYS):
        fmt = core.get_video_format(fmt)
        flt, bits = fmt.sample_type == vs.FLOAT, fmt.bits_per_sample
        kind = numpy.float32 if flt else numpy.uint8 if bits == 8 else numpy.uint16
        make = (lambda: rng.random((201, 333)).astype(kind)) if flt else (lambda: rng.integers(0, 1 << bits, (201, 333)).astype(kind))
        a, b = make(), make()
        ca, cb = to_clip([[a]], fmt), to_clip([[b]], fmt)
        out = numpy.zeros_like(a)
        lib.t_merge(a.ctypes.data, b.ctypes.data, out.ctypes.data, a.strides[0], 333, 201, bits)
        expected = numpy.asarray(core.std.Merge(ca, cb, weight=[0.5]).get_frame(0)[0])
        report(f'merge {fmt.name}', int((numpy.abs(out - expected) > 1e-6).sum() if flt else (out != expected).sum()), a.size)
        lib.t_denoise(a.ctypes.data, out.ctypes.data, a.strides[0], 333, 201, bits)
        expected = numpy.asarray(core.zsmooth.RemoveGrain(core.zsmooth.RemoveGrain(ca, 2), 12).get_frame(0)[0])
        report(f'denoise {fmt.name}', int((numpy.abs(out - expected) > 1e-6).sum() if flt else (out != expected).sum()), a.size)
        if bits == 8:
            wrong = 0
            for w, h in ((333, 201), (32, 32), (84, 60), (17, 9)):
                x, y = numpy.ascontiguousarray(a[:h, :w]), numpy.ascontiguousarray(b[:h, :w])
                props = core.std.PlaneStats(to_clip([[x]], fmt), to_clip([[y]], fmt)).get_frame(0).props
                r = numpy.zeros(2, numpy.int32)
                lib.t_minmax(x.ctypes.data, w, w, h, r.ctypes.data)
                wrong += r.tolist() != [props['PlaneStatsMin'], props['PlaneStatsMax']]
                wrong += lib.t_motion(x.ctypes.data, y.ctypes.data, w, w, h) != props['PlaneStatsDiff'] * 255.0 + script._MAGIC_OFFSET
            report('statistics', wrong, 8)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--lib', required=True)
    parser.add_argument('--scripts', help='folder of deblendS.py and its modules, for everything but the jumps')
    parser.add_argument('--plugins', nargs='*', default=[])
    parser.add_argument('--reference', help='folder written by reference.py')
    parser.add_argument('--opt', type=int, help='only this instruction set')
    parser.add_argument('--only', nargs='*', default=['reference', 'decisions', 'jumps', 'cadence', 'pictures', 'small'])
    args = parser.parse_args()
    lib = load(args.lib)
    if set(args.only) == {'jumps'}:
        test_jumps(lib, None)
        return 1 if failures else 0
    if not args.scripts or core is None:
        parser.error('everything but the jumps needs --scripts and VapourSynth')
    for plugin in args.plugins:
        core.std.LoadPlugin(os.path.abspath(plugin))
    sys.path.insert(0, os.path.abspath(args.scripts))
    import deblendS
    if 'reference' in args.only and args.reference:
        test_reference(lib, deblendS, args.reference)
    for name, test in (('decisions', test_decisions), ('jumps', test_jumps), ('cadence', test_cadence)):
        if name in args.only:
            test(lib, deblendS)
    for opt in (range(6) if args.opt is None else [args.opt]) if {'pictures', 'small'} & set(args.only) else []:
        level = lib.t_kernels(opt)
        if level is None:
            print(f'--   opt {opt} not available')
            continue
        print(f'--   {level.decode()}')
        for name, test in (('pictures', test_pictures), ('small', test_small)):
            if name in args.only:
                test(lib, deblendS)
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
