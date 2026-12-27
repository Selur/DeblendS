"""Reference results of the Python script deblendS.py, which the plugin has to reproduce.

    python reference.py --scripts DIR --plugins DLL... --out DIR CLIP...      record
    python reference.py --scripts DIR --plugins DLL... --check DIR CLIP...    compare with a recorded set

CLIP is a video file, or "synthetic" for a generated clip with known blends. Per clip one JSON file (gzip):

  stats      the four numbers per frame the decision works on, per detection setup (chroma, bsize, pp mode, denoise)
  decisions  SHA-256 over [target, use_mec, is_blend, use_pp] of every frame, for omode x mode x thresh x bsize x denoise
  full       the decisions themselves for the default thresh, bsize and no denoise
  pictures   MD5 of every output frame, 8 and 10 bit, for each omode with mode 2 and -4
"""
import argparse
import gzip
import hashlib
import json
import os
import sys
import tempfile

import numpy
import vapoursynth as vs

core = vs.core

OMODES = [1, 2, 3, 4, 5, 6, 'pp0', 'pp1', 'pp2', 'pp3']
MODES = range(-4, 5)
THRESH = [8, 16, 32]
BSIZE = [16, 32, 48]
DENOISE = [None, 'RemoveGrain']


def synthetic(frames):
    """Moving squares on a gradient at 24 fps, blended to 30 fps by exposure time: frame k covers 0.8 k to 0.8 k + 0.8 film frames."""
    width, height = 320, 240
    ys, xs = numpy.mgrid[0:height, 0:width]

    def film(i):
        picture = 40.0 + xs * 0.3 + ys * 0.2
        for s in range(6):
            x, y = (37 * s + (3 + s) * i) % (width - 40), (29 * s + (1 + s % 3) * 2 * i) % (height - 40)
            picture[y:y + 24 + 2 * s, x:x + 30] = 60 + 28 * s
        return picture

    def draw(n, f):
        first = int(n * 4 // 5)
        share = min(1.0, (first + 1 - n * 0.8) / 0.8)
        picture = film(first) * share + (film(first + 1) * (1 - share) if share < 1 else 0)
        out = f.copy()
        numpy.copyto(numpy.asarray(out[0]), numpy.rint(picture).astype(numpy.uint8))
        for p in (1, 2):
            numpy.copyto(numpy.asarray(out[p]), numpy.rint(picture[::2, ::2] / 2 + 60 + 10 * p).astype(numpy.uint8))
        return out

    blank = core.std.BlankClip(width=width, height=height, format=vs.YUV420P8, length=frames, fpsnum=30000, fpsden=1001)
    return core.std.ModifyFrame(blank, blank, draw)


def load(name, frames, work):
    if name == 'synthetic':
        return synthetic(frames)
    index = os.path.join(work, hashlib.md5(name.encode()).hexdigest() + '.lwi')
    clip = core.lsmas.LWLibavSource(name, cachefile=index)
    # resize scales frames flagged as interlaced by fields, and the flag a source filter reports can depend on the order of the requests
    return clip[:frames].std.SetFieldBased(0).resize.Point(format=vs.YUV420P8)


def capture(script):
    """The script's own setup with an engine that measures every detection setup only once."""
    cache, engines = {}, []

    class Engine(script.Engine):
        def __init__(self, **kwargs):
            super().__init__(**kwargs)
            self.key = None
            engines.append(self)

        def measure(self, key):
            if key not in cache:
                nodes = [self._bclp, self._dclp] + ([self._dcmot] if self._dcmot is not None else [])
                columns = [[(f.props['PlaneStatsMin'], f.props['PlaneStatsMax'], f.props.get('PlaneStatsDiff', 0.0))
                            for f in node.frames(close=True)] for node in nodes]
                cache[key] = columns
            self.key = key

        def _fetch(self, n):
            if self.key is None:
                return super()._fetch(n)
            c = cache[self.key]
            pick = [column[min(n, len(column) - 1)] for column in c]
            motion = float(pick[2][2]) * 255.0 + script._MAGIC_OFFSET if len(c) > 2 else 1.0
            return script.RawStats(b_min=float(pick[0][0]), b_max=float(pick[0][1]), d_max=float(pick[1][1]), dc_diff=motion)

    script.Engine = Engine
    return cache, engines


def decide(engine, frames):
    result = []
    for n in range(frames):
        target, use_mec, _, use_pp = engine.get(n)
        t = max(0, min(target, frames - 1))
        result.append([t, int(use_mec), int(engine.get(t)[2]), int(use_pp)])
    return result


def digest(clip):
    return [hashlib.md5(b''.join(numpy.asarray(f[p]).tobytes() for p in range(f.format.num_planes))).hexdigest()
            for f in clip.frames(close=True)]


def record(script, clip):
    rate = clip.fps_num / clip.fps_den
    target = 24000 / 1001 if rate > 24.5 else rate * 0.8
    result = {'frames': clip.num_frames, 'fps': [clip.fps_num, clip.fps_den], 'true_fps': target, 'decisions': {}, 'full': {}, 'pictures': {}}
    plain = script.Engine
    for depth, fmt in ((8, vs.YUV420P8), (10, vs.YUV420P10)):
        source = clip.resize.Point(format=fmt)
        for omode in OMODES:
            for mode in (2, -4):
                result['pictures'][f'{depth}/{omode}/{mode}'] = digest(script.deblendS(source, true_fps=target, omode=omode, mode=mode))
    cache, engines = capture(script)
    for omode in OMODES:
        bom = isinstance(omode, str)
        for mode in MODES:
            for bsize in BSIZE:
                for denoise in DENOISE:
                    key = f"{'chroma' if mode < 0 else 'luma'}/{bsize}/{'pp' if bom else 'motion' if omode == 6 else 'plain'}/{denoise}"
                    for thresh in THRESH:
                        # the pp clip is not needed for the decision
                        script._build_pp_clip, build = (lambda source, *a, **k: source), script._build_pp_clip
                        script.deblendS(clip, true_fps=target, omode=omode, mode=mode, bsize=bsize, thresh=thresh, denoise=denoise)
                        script._build_pp_clip = build
                        engine = engines.pop()
                        engine.measure(key)
                        rows = decide(engine, clip.num_frames)
                        name = f'{omode}/{mode}/{thresh}/{bsize}/{denoise}'
                        result['decisions'][name] = hashlib.sha256(json.dumps(rows).encode()).hexdigest()
                        if thresh == 16 and bsize == 32 and denoise is None:
                            result['full'][name] = rows
    script.Engine = plain
    result['stats'] = cache
    return json.loads(json.dumps(result))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--scripts', required=True, help='folder of deblendS.py and its modules')
    parser.add_argument('--plugins', nargs='*', default=[], help='plugins to load')
    parser.add_argument('--frames', type=int, default=300)
    parser.add_argument('--out')
    parser.add_argument('--check')
    parser.add_argument('clips', nargs='+')
    args = parser.parse_args()
    if bool(args.out) == bool(args.check):
        parser.error('give either --out or --check')
    for plugin in args.plugins:
        core.std.LoadPlugin(os.path.abspath(plugin))
    sys.path.insert(0, os.path.abspath(args.scripts))
    import deblendS
    bad = 0
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as work:
        for name in args.clips:
            result = record(deblendS, load(name, args.frames, work))
            file = os.path.join(args.out or args.check, os.path.basename(name) + '.json.gz')
            if args.out:
                os.makedirs(args.out, exist_ok=True)
                with gzip.open(file, 'wt', encoding='utf-8') as f:
                    json.dump(result, f)
                blends = sum(row[2] for row in result['full']['6/2/16/32/None'])
                print(f"{name}: {result['frames']} frames, {len(result['decisions'])} decision sets, "
                      f"{len(result['pictures'])} picture sets, {blends} blends with the defaults", flush=True)
                continue
            with gzip.open(file, 'rt', encoding='utf-8') as f:
                expected = json.load(f)
            wrong = [f'{part} {key}' for part in ('stats', 'decisions', 'full', 'pictures')
                     for key in sorted(set(expected[part]) | set(result[part])) if expected[part].get(key) != result[part].get(key)]
            wrong += [key for key in ('frames', 'fps', 'true_fps') if expected[key] != result[key]]
            bad += bool(wrong)
            print(f"{name}: {'OK' if not wrong else f'{len(wrong)} differences, first: ' + ', '.join(wrong[:5])}", flush=True)
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
