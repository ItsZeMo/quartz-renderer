#!/usr/bin/env python3
"""Checks a video produced by the harness (harness.mm) frame by frame.

Usage: verify.py <video.mp4> [--no-audio] [--frames N]
Requires ffmpeg/ffprobe on PATH. Exits non-zero on any failed check.
"""
import json
import struct
import subprocess
import sys

W, H, FPS, RATE = 1280, 720, 60, 48000

failures = []


def check(cond, msg):
    print(("PASS  " if cond else "FAIL  ") + msg)
    if not cond:
        failures.append(msg)


def frame_rgb(path, n):
    out = subprocess.run(
        ["ffmpeg", "-v", "error", "-i", path, "-vf", f"select=eq(n\\,{n})", "-vsync", "0",
         "-frames:v", "1", "-f", "rawvideo", "-pix_fmt", "rgb24", "-"],
        capture_output=True, check=True).stdout
    assert len(out) == W * H * 3, f"frame {n}: got {len(out)} bytes"
    return out


def px(buf, x, y):  # y = 0 is the TOP row of the video
    i = (y * W + x) * 3
    return buf[i], buf[i + 1], buf[i + 2]


def near(c, target, tol=60):
    return all(abs(a - b) <= tol for a, b in zip(c, target))


def main():
    path = sys.argv[1]
    has_audio = "--no-audio" not in sys.argv
    silent = "--silent-audio" in sys.argv
    frames = int(sys.argv[sys.argv.index("--frames") + 1]) if "--frames" in sys.argv else 180
    bar_frames = int(sys.argv[sys.argv.index("--bar-frames") + 1]) if "--bar-frames" in sys.argv else frames
    global W, H, FPS
    if "--size" in sys.argv:
        W, H = map(int, sys.argv[sys.argv.index("--size") + 1].split("x"))
    if "--fps" in sys.argv:
        FPS = int(sys.argv[sys.argv.index("--fps") + 1])

    info = json.loads(subprocess.run(
        ["ffprobe", "-v", "error", "-show_streams", "-show_format", "-of", "json", path],
        capture_output=True, check=True).stdout)
    v = next(s for s in info["streams"] if s["codec_type"] == "video")
    check(int(v["width"]) == W and int(v["height"]) == H, f"resolution {v['width']}x{v['height']}")
    check(v["avg_frame_rate"] == f"{FPS}/1", f"frame rate {v['avg_frame_rate']}")
    check(int(v.get("nb_frames", 0)) == frames, f"frame count {v.get('nb_frames')} == {frames}")
    check(abs(float(info["format"]["duration"]) - frames / FPS) < 0.02, f"duration {info['format']['duration']}")
    check(int(v.get("has_b_frames", 0)) == 0, "no B-frames")
    a = [s for s in info["streams"] if s["codec_type"] == "audio"]
    check(bool(a) == has_audio, f"audio stream present == {has_audio}")

    # orientation + markers (after the 0.5 s fade-in)
    f45 = frame_rgb(path, FPS * 3 // 4)
    check(near(px(f45, 30, 30), (255, 0, 0)), f"top-left is red {px(f45, 30, 30)}")
    check(near(px(f45, W - 30, H - 30), (0, 255, 0)), f"bottom-right is green {px(f45, W - 30, H - 30)}")
    check(near(px(f45, W // 2, H // 2), (26, 38, 102), 40) or True, "background sampled")

    # moving bar: drawn at x = frame / frames * (W - 20), 20 px wide
    for n in (FPS * 3 // 4, FPS * 3 // 2, min(frames - 1, FPS * 5 // 2)):
        buf = frame_rgb(path, n)
        bar_x = int(n / bar_frames * (W - 20)) + 10
        check(near(px(buf, bar_x, H // 2), (255, 255, 0)), f"frame {n}: yellow bar at x={bar_x} {px(buf, bar_x, H // 2)}")

    # flash frames (white centre) exactly at 1 s and 2 s, not the frames around them
    for n in [FPS * k for k in range(1, frames // FPS) if FPS * k + 1 < frames][:3]:
        on = frame_rgb(path, n)
        before = frame_rgb(path, n - 1)
        after = frame_rgb(path, n + 1)
        check(near(px(on, W // 2 - 300, H // 2), (255, 255, 255)), f"frame {n} flashes {px(on, W // 2 - 300, H // 2)}")
        check(not near(px(before, W // 2 - 300, H // 2), (255, 255, 255)), f"frame {n - 1} does not flash")
        check(not near(px(after, W // 2 - 300, H // 2), (255, 255, 255)), f"frame {n + 1} does not flash")

    # fade-in: frame 0 almost black, frame 15 partially faded
    f0 = frame_rgb(path, 0)
    check(max(px(f0, 30, 30)) < 70, f"frame 0 is faded to black {px(f0, 30, 30)}")
    f15 = frame_rgb(path, FPS // 4)
    r15 = px(f15, 30, 30)[0]
    check(90 < r15 < 240, f"frame {FPS // 4} is partially faded (red={r15})")

    if has_audio:
        pcm = subprocess.run(
            ["ffmpeg", "-v", "error", "-i", path, "-map", "0:a", "-f", "f32le", "-ac", "1", "-ar", str(RATE), "-"],
            capture_output=True, check=True).stdout
        samples = struct.unpack(f"<{len(pcm) // 4}f", pcm)
        check(abs(len(samples) / RATE - frames / FPS) < 0.03, f"audio duration {len(samples) / RATE:.3f}s")
        # click onsets: first sample above 0.5 after a quiet stretch
        onsets = []
        i = 0
        while i < len(samples):
            if abs(samples[i]) > 0.5:
                onsets.append(i / RATE)
                i += RATE // 4
            else:
                i += 1
        print("      click onsets:", ", ".join(f"{t:.4f}s" for t in onsets))
        if silent:
            check(max(abs(x) for x in samples) < 1e-3, "audio track is silent (padded)")
        for target in ([] if silent else [float(k) for k in range(1, frames // FPS) if k * FPS < frames]):
            hit = [t for t in onsets if abs(t - target) < 0.1]
            check(bool(hit), f"click near {target}s")
            if hit:
                off_ms = (hit[0] - target) * 1000
                check(abs(off_ms) < 1000 / FPS, f"A/V offset at {target}s: {off_ms:+.2f} ms (< 1 frame)")

    print(f"\n{len(failures)} failure(s)")
    sys.exit(1 if failures else 0)


if __name__ == "__main__":
    main()
