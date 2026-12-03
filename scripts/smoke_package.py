#!/usr/bin/env python3
"""Smoke test of a packaged NyxMap, run from the extracted archive on the CI runner (not the build tree).

Checks that the NDI and OMT libraries shipped with it load (--check-libraries), then renders a small project headless
(--render --strict): an ISF generator from the package's own isf folder, an image and a video decoded by the package's
FFmpeg. Fails if the program cannot start (a library missing), the project does
not load, a layer or an effect is in error, or no picture is written.

usage: smoke_package.py <NyxMap executable> <isf folder> <test media folder> <work folder>
"""
import json
import os
import subprocess
import sys


def main():
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    if len(args) != 4:
        print(__doc__)
        return 2
    exe, isf, media, work = (os.path.abspath(a) for a in args)
    os.makedirs(work, exist_ok=True)
    # Exercise the waveform shader on Direct3D, where an incomplete return path failed.
    shader = 'Audio Waveform Shape.fs' if sys.platform == 'win32' else 'TestPattern.fs'
    gen = os.path.join(isf, 'generators', shader)
    for path in (exe, gen, os.path.join(media, 'h264.mp4'), os.path.join(media, 'bars.png')):
        if not os.path.exists(path):
            print(f'missing: {path}')
            return 1
    full = {"corners": [[0, 0], [1, 0], [1, 1], [0, 1]], "cols": 4, "rows": 4, "offsets": [[0, 0]] * 16}
    layer = lambda name, source: {"name": name, "enable": True, "opacity": 1.0, "blend_mode": "normal",
                                  "source": source, "fx": [], "spatial": full}
    project = {"app": "NyxMap", "format_version": 1, "composition": {"width": 320, "height": 180}, "layers": [
        layer("ISF generator", {"type": "isf", "path": gen, "width": 320, "height": 180}),
        layer("Bars", {"type": "image", "path": os.path.join(media, 'bars.png')}),
        layer("Video", {"type": "video", "path": os.path.join(media, 'h264.mp4'), "loop": True, "speed": 1,
                        "playing": True}),
    ]}
    # NDI and OMT ship with the package: both must load from where it put them
    try:
        libs = subprocess.run([exe, '--check-libraries'], timeout=60, capture_output=True, text=True)
    except subprocess.TimeoutExpired:
        print('FAIL: --check-libraries did not finish within a minute')
        return 1
    print(libs.stdout + libs.stderr, end='', flush=True)
    if libs.returncode != 0:
        print(f'FAIL: the NDI or OMT library of the package does not load (exit code {libs.returncode})')
        return 1
    if sys.platform == 'win32':
        env = dict(os.environ, QT_MEDIA_BACKEND='ffmpeg', QT_DEBUG_PLUGINS='1', QT_FORCE_STDERR_LOGGING='1')
        try:
            media_check = subprocess.run(
                [exe, '--check-qt-multimedia', os.path.join(media, 'h264.mp4')],
                env=env, timeout=30,
            )
        except subprocess.TimeoutExpired:
            print('FAIL: the Qt Multimedia probe timed out')
            return 1
        if media_check.returncode != 0:
            print(f'FAIL: Qt Multimedia decode exited with {media_check.returncode}')
            return 1

    if not render(exe, work, 'smoke', project):
        return 1
    if sys.platform == 'win32':
        # Neutral audio makes the circle deterministic even on machines without a capture device.
        source = dict(project['layers'][0]['source'], params={'param/audioGain': 0})
        waveform = dict(project, layers=[layer('Waveform', source)])
        if not render(exe, work, 'waveform', waveform):
            return 1
    return 0


def render(exe, work, name, project):
    proj = os.path.join(work, name + '.nyxmap')
    with open(proj, 'w', encoding='utf-8') as f:
        json.dump(project, f, indent=1)
    out = os.path.join(work, name + '.png')
    if os.path.exists(out):
        os.remove(out)
    cmd = [exe, '--render', out, '--frames', '10', '--strict', proj]
    print(' '.join(cmd), flush=True)
    try:
        rc = subprocess.run(cmd, timeout=180).returncode
    except subprocess.TimeoutExpired:
        print('FAIL: the packaged program did not finish within 3 minutes')
        return False
    meaning = {0: 'rendered', 1: 'no graphics device (Metal, Direct3D 11 or Vulkan)', 2: 'output not written', 3: 'project not loaded',
               4: 'a layer or an effect in error'}
    print(f'exit code {rc}: {meaning.get(rc, "did not start or crashed (a library missing?)")}')
    if rc != 0:
        return False
    if not os.path.exists(out) or os.path.getsize(out) < 100:
        print('FAIL: no picture written')
        return False
    print(f'OK: {out} ({os.path.getsize(out)} bytes)')
    return True


if __name__ == '__main__':
    sys.exit(main())
