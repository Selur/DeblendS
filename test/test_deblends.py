"""Self-contained test of the installed plugin (or of the file given as argument), used by CI.

A generated clip with known blends goes through every mode; decisions and pictures must equal test/expected.json on every
system. With --record the file is written instead: only after test_core.py and test_plugin.py have passed.
"""
import hashlib
import json
import os
import random
import sys
import tempfile

import vapoursynth as vs

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import reference as ref  # noqa: E402

core = vs.core
EXPECTED = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'expected.json')
FRAMES = 120


def results():
    base = ref.synthetic(FRAMES)
    out = {}
    for name in ('YUV420P8', 'YUV420P10', 'YUV422P16', 'YUV444P8', 'YUV444PS', 'GRAY8', 'GRAY16'):
        clip = base.resize.Bicubic(format=getattr(vs, name))
        for omode in ref.OMODES:
            if name == 'YUV444PS' and str(omode).startswith('pp'):
                continue
            for extra in (dict(), dict(mode=-4, thresh=8, bsize=16), dict(denoise=1)):
                if name == 'YUV444PS' and 'denoise' in extra:
                    continue
                made = core.deblends.DeblendS(clip, omode=str(omode), fpsnum=24000, fpsden=1001, **extra)
                decisions, pictures = [], hashlib.md5()
                for f in made.frames(close=True):
                    p = f.props
                    decisions.append(f"{p['DeblendTarget']}{'m' * p['DeblendUseMec']}{'b' * p['DeblendIsBlend']}{'r' * p['DeblendUsePP']}")
                    if name != 'YUV444PS':
                        for plane in range(f.format.num_planes):
                            pictures.update(ref.numpy.asarray(f[plane]).tobytes())
                out[f'{name} {omode} {extra}'] = [' '.join(decisions), pictures.hexdigest()]
    return out


def main():
    args = sys.argv[1:]
    record = '--record' in args
    for plugin in (a for a in args if not a.startswith('--')):
        core.std.LoadPlugin(os.path.abspath(plugin))
    got = results()
    if record:
        with open(EXPECTED, 'w', encoding='utf-8', newline='\n') as f:
            json.dump(got, f, indent=1)
        print(len(got), 'cases recorded')
        return 0
    with open(EXPECTED, encoding='utf-8') as f:
        expected = json.load(f)
    failed = [f'{k}: ' + ('decisions' if got.get(k, [0])[0] != v[0] else 'pictures') for k, v in expected.items() if got.get(k) != v]
    print(f'recorded results: {len(expected) - len(failed)} of {len(expected)} equal')

    clip = ref.synthetic(FRAMES)

    def make(**kw):
        return core.deblends.DeblendS(clip, fpsnum=24000, fpsden=1001, **kw)
    straight = ref.digest(make())
    checks = {'rate': make().fps == vs.core.std.BlankClip(fpsnum=24000, fpsden=1001).fps and len(straight) == 96}
    order = random.Random(1).sample(range(len(straight)), len(straight))
    for name, sequence in (('random', order), ('backward', range(len(straight) - 1, -1, -1))):
        jumping, seen = make(), {}
        for n in sequence:
            with jumping.get_frame(n) as f:
                seen[n] = hashlib.md5(b''.join(ref.numpy.asarray(f[p]).tobytes() for p in range(3))).hexdigest()
        checks[name + ' access'] = [seen[n] for n in range(len(straight))] == straight
    threads = core.num_threads
    core.num_threads = 1
    checks['one thread'] = ref.digest(make()) == straight
    core.num_threads = threads
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as folder:
        path = os.path.join(folder, 'statistics.bin')
        checks['statistics file while scanning'] = ref.digest(make(statsfile=path)) == straight and os.path.exists(path)
        checks['statistics file read'] = ref.digest(make(statsfile=path)) == straight
    # Gray gives the luma of YUV, as long as the chroma takes no part in the detection
    luma = True
    for omode in ('6', '5', 'pp3'):
        colour = core.deblends.DeblendS(clip.resize.Bicubic(format=vs.YUV444P8), omode=omode, fpsnum=24000, fpsden=1001).std.ShufflePlanes(0, vs.GRAY)
        gray = core.deblends.DeblendS(clip.resize.Bicubic(format=vs.GRAY8), omode=omode, fpsnum=24000, fpsden=1001)
        luma = luma and len(colour) == len(gray) and all(ref.numpy.array_equal(ref.numpy.asarray(a[0]), ref.numpy.asarray(b[0])) for a, b in zip(colour.frames(close=True), gray.frames(close=True)))
    checks['gray equals luma'] = luma
    with make(show=1).get_frame(20) as f:
        checks['statistics in the properties'] = {'DeblendBlendMin', 'DeblendBlendMax', 'DeblendDiffMax', 'DeblendMotion'} <= set(f.props)
    nowhere = os.path.join(tempfile.gettempdir(), 'deblends-no-such-folder', 'statistics.bin')
    for name, kw in (('error', dict(omode='7')), ('error: dclip length', dict(dclip=clip[:-1])), ('error: statistics file path', dict(statsfile=nowhere))):
        try:
            make(**kw)
            checks[name] = False
        except vs.Error:
            checks[name] = True
    for name, good in checks.items():
        print('ok  ' if good else 'FAIL', name)
        if not good:
            failed.append(name)
    for line in failed[:20]:
        print('FAIL', line)
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
