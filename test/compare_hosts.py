"""Compares the VapourSynth and the AviSynth+ interface of the same build (Windows).

    python compare_hosts.py --plugin DeblendS.dll --avs2yuv avs2yuv64.exe --avs-source BestSource.dll --vs-source libbestsource.dll
        --plugins DLL... --work DIR CLIP...

Every clip is written to y4m once and read with BestSource in both hosts; every output frame and the statistics files must be
equal. CLIP is a video file (then --plugins needs LSMASHSource) or "synthetic".
"""
import argparse
import hashlib
import os
import re
import subprocess
import sys

import numpy
import vapoursynth as vs

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import reference as ref  # noqa: E402

core = vs.core
failures = 0


def report(name, wrong, detail=''):
    global failures
    failures += bool(wrong)
    print(f"{'FAIL' if wrong else 'ok  '} {name} {detail}".rstrip(), flush=True)


def forward(path):
    return os.path.abspath(path).replace('\\', '/')


def avs_frames(tool, script, text):
    """MD5 of every output frame and the frame rate."""
    with open(script, 'w', encoding='utf-8') as f:
        f.write(text)
    p = subprocess.Popen([tool, '-nstdr', script, '-o', '-'], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    header = p.stdout.readline().decode()
    hashes, rate = [], None
    if header.startswith('YUV4MPEG2'):
        width, height, rate = int(re.search(r' W(\d+)', header)[1]), int(re.search(r' H(\d+)', header)[1]), re.search(r' F(\d+:\d+)', header)[1]
        chroma = re.search(r' C(\S+)', header)[1]
        size = width * height * {'420': 3, '422': 4, '444': 6, 'mon': 2}[chroma[:3]] // 2 * (2 if re.search(r'(p|mono)1[0-6]', chroma) else 1)
        while p.stdout.readline():
            data = p.stdout.read(size)
            if len(data) < size:
                break
            hashes.append(hashlib.md5(data).hexdigest())
    error = p.stderr.read().decode(errors='replace')
    if p.wait() or not hashes:
        raise RuntimeError(f'{text}\n{error[-500:]}')
    return hashes, rate


def vs_frames(clip):
    return [hashlib.md5(b''.join(numpy.asarray(f[p]).tobytes() for p in range(f.format.num_planes))).hexdigest() for f in clip.frames(close=True)]


CASES = [dict(omode=o, mode=m) for o in ('1', '2', '3', '4', '5', '6', 'pp0', 'pp1', 'pp2', 'pp3') for m in (2, -4)]
CASES += [dict(omode='6', mode=4, thresh=8.0, bsize=16), dict(omode='6', denoise=1), dict(omode='5', mode=-1, denoise=1), dict(omode='6', fpsnum=15),
          dict(omode='6', interp=True), dict(omode='1', dclip=True), dict(omode='6', bsize=100, mode=-3), dict(omode='pp3', opt=1), dict(omode='6', opt=0)]


def compare(args, name, clip):
    base = re.sub(r'\W+', '_', os.path.basename(name))
    for fmt in args.formats:
        y4m = os.path.join(args.work, f'{base}_{fmt}.y4m')
        with open(y4m, 'wb') as f:
            clip.resize.Point(format=getattr(vs, fmt)).output(f, y4m=True)
        source = core.bs.VideoSource(y4m, cachemode=0)
        load = f'LoadPlugin("{forward(args.avs_source)}")\nLoadPlugin("{forward(args.plugin)}")\nv = BSVideoSource("{forward(y4m)}", cachemode=0)\n'
        script = os.path.join(args.work, f'{base}_{fmt}.avs')
        num, den = (24000, 1001) if clip.fps_num / clip.fps_den > 24.5 else (clip.fps_num * 4, clip.fps_den * 5)
        wrong = []
        for case in CASES if fmt == 'YUV420P8' else CASES[::2]:
            kw = {'fpsnum': num, 'fpsden': den, **case}
            if 'fpsnum' in case:
                kw['fpsden'] = 1
            clips = {k: source.std.FlipVertical() for k in ('interp', 'dclip') if kw.pop(k, False)}
            text = ', '.join([f'{k}=FlipVertical(v)' for k in clips] + [f'{k}="{v}"' if isinstance(v, str) else f'{k}={bool(v)}' if k == 'denoise' else f'{k}={v}' for k, v in kw.items()])
            expected = core.deblends.DeblendS(source, **clips, **kw)
            got, rate = avs_frames(args.avs2yuv, script, f'{load}DeblendS(v, {text})\n')
            if got != vs_frames(expected) or rate != f'{expected.fps_num}:{expected.fps_den}':
                wrong.append(f'{case} {rate} {len(got)}')
        report(f'{base} {fmt}', wrong, '; '.join(wrong[:3]))
        if fmt != 'YUV420P8':
            continue
        kw = dict(fpsnum=num, fpsden=den)
        expected = vs_frames(core.deblends.DeblendS(source, **kw))
        call = f'DeblendS(v, fpsnum={num}, fpsden={den}'
        report(f'{base} backward', avs_frames(args.avs2yuv, script, f'{load}{call}).Reverse()\n')[0] != expected[::-1])
        for threads in (4, 16):
            runs = [avs_frames(args.avs2yuv, script, f'{load}{call})\nPrefetch({threads})\n')[0] for _ in range(3)]
            report(f'{base} Prefetch({threads})', any(r != expected for r in runs))
        mine, theirs = (os.path.join(args.work, f'{base}_{h}.stats') for h in ('vs', 'avs'))
        for path in (mine, theirs):
            if os.path.exists(path):
                os.remove(path)
        vs_frames(core.deblends.DeblendS(source, statsfile=mine, **kw))
        first = avs_frames(args.avs2yuv, script, f'{load}{call}, statsfile="{forward(theirs)}")\n')[0]
        with open(mine, 'rb') as a, open(theirs, 'rb') as b:
            report(f'{base} statistics files', a.read() != b.read() or first != expected)
        stamp = os.stat(mine).st_mtime_ns
        read = avs_frames(args.avs2yuv, script, f'{load}{call}, statsfile="{forward(mine)}")\n')[0]
        report(f'{base} file of VapourSynth read in AviSynth+', read != expected or os.stat(mine).st_mtime_ns != stamp)
        shown = avs_frames(args.avs2yuv, script, f'{load}{call}, show=true)\n')[0]
        report(f'{base} show', shown != vs_frames(core.deblends.DeblendS(source, show=1, **kw)) or any(a == b for a, b in zip(shown, expected)))
        for bad in ('omode="7"', 'mode=5', 'bsize=4', 'opt=9', 'fpsden=0'):
            try:
                avs_frames(args.avs2yuv, script, f'{load}DeblendS(v, {bad})\n')
                report(f'{base} error {bad}', True)
            except RuntimeError as e:
                report(f'{base} error {bad}', 'DeblendS: ' not in str(e).rsplit('\n', 2)[-1] and 'DeblendS: ' not in str(e))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--plugin', required=True)
    parser.add_argument('--avs2yuv', required=True)
    parser.add_argument('--avs-source', required=True)
    parser.add_argument('--vs-source', required=True)
    parser.add_argument('--plugins', nargs='*', default=[])
    parser.add_argument('--work', required=True)
    parser.add_argument('--frames', type=int, default=200)
    parser.add_argument('--formats', nargs='*', default=['YUV420P8', 'YUV420P10', 'YUV422P16', 'YUV444P8'])
    parser.add_argument('--clips', nargs='+', default=['synthetic'])
    args = parser.parse_args()
    os.makedirs(args.work, exist_ok=True)
    for plugin in [args.plugin, args.vs_source, *args.plugins]:
        core.std.LoadPlugin(os.path.abspath(plugin))
    for name in args.clips:
        compare(args, name, ref.load(name, args.frames, args.work))
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
