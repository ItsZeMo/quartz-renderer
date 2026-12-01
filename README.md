# Quartz Renderer (iOS)

Frame-perfect internal renderer for Geometry Dash on iOS (Geode). It is a port of the renderer
from the [Silicate](https://geode-sdk.org/mods/peony.silicate) bot, **version 1.1.0**, the last
release published under the GPL-3.0. Only the renderer was ported, not the bot, so it records
whatever plays in the level: you, or a macro played by any bot (Eclipse, Astral, ...).

Target: **Geode 6.0.0, Geometry Dash 2.2091, iOS** (JIT and JIT-less launchers).

## How it works

Same design as Silicate's renderer; what changed is the platform layer:

| | Silicate 1.1.0 (Windows) | Quartz (iOS) |
|---|---|---|
| Frame timing | `CCDirector::drawScene` hook advances the scheduler by exactly `1/FPS` | same, plus a last-priority `CCScheduler::update` hook that keeps `dt` exact even if a bot's speedhack is on |
| Output resolution | `CCEGLViewProtocol::setFrameSize` + `updateScreenScale` ("silentChangeSize"), shader layer resized | same |
| Capture | scene -> FBO -> YUV shader passes -> PBO ring + `glFenceSync` | scene -> FBO -> flip/fade pass straight into IOSurface `CVPixelBuffer`s (`CVOpenGLESTextureCache`) + `APPLE_sync` fences; automatic `glReadPixels` fallback |
| Video encoder | FFmpeg (`h264_nvenc`/`amf`/`qsv`/`libx264`) | VideoToolbox hardware H.264 / HEVC |
| Muxer | FFmpeg `av_interleaved_write_frame` | AVAssetWriter (passthrough video + AAC) |
| Audio | FMOD switched to `NOSOUND_NRT`, DSP on the master group, mixed block by block up to the video clock | same, sample-exact target per frame |
| Fade in/out, after-end time, volumes, name template, auto exit | yes | yes |
| UI | ImGui-style window (tabby) | pause-menu popup, REC button on the level page, Geode mod settings |

Video and audio are encoded separately and only meet in the muxer, like FFmpeg does. Letting
AVAssetWriter encode raw video itself deadlocks: it waits for audio up to the next interleaving
chunk, and in a render that audio only exists after the game has advanced.

## Usage

1. Configure resolution, FPS, bitrate, codec, volumes and timing in the mod settings.
2. Load the macro in your bot and enable playback. **Turn off frame stepping** in the bot.
   Speedhack and "audio speed" are neutralised while rendering (see *Lock Render Delta*), but
   turning them off is still cleaner.
3. Arm the renderer, either way:
   - on the level page tap the **REC** button, then press Play: the render starts with the
     attempt and the level is laid out for the output aspect ratio from the start
     (Silicate's "Start");
   - in the pause menu tap **REC** -> **Restart & Record** or **Record Here** (Silicate's
     "Start Here").
4. The render stops by itself `After End` seconds after the level is completed (turn off
   *Stop On Level Complete* for multi-attempt macros and use **Stop & Save**). Leaving the
   level or switching apps also stops it and saves what was recorded.
5. Videos go to `geode-persistent/zemo.quartz-renderer/videos` in the game's Documents
   (Files app). *Share When Done* opens the share sheet. The pause menu popup has
   **Folder** and **Share Last** buttons.

Video name tags: `%name%`, `%id%`, `%creator%`, `%difficulty%`, `%rand%`.

## Building

```bash
export GEODE_SDK=/path/to/geode/sdk   # Geode SDK 6.0.0
geode sdk install-binaries -p ios -v 6.0.0
geode build -p ios
```

The `.geode` package ends up in `build-ios/`.

After changing hooks, check that no hooked function is too small to patch (a hook on a
4-byte iOS function overwrites the next one and crashes the game):

```bash
python3 tools/check_hooks.py build-ios/zemo.quartz-renderer.ios.dylib build-ios/_deps/bindings-src/bindings/2.2091
```

### Simulator test harness

`harness/` drives the real capture and encoder code on the iOS simulator in an OpenGL ES 2
context, the way the renderer does in game, with a synthetic scene and audio. It also checks
that every GL state cocos2d caches is restored. `verify.py` then checks the MP4 frame by frame:
orientation, colours, frame order, fade curve, and A/V sync against the clicks.

```bash
harness/run.sh out                                    # build for the simulator
xcrun simctl spawn booted out/harness out/test.mp4 h264 on 180
python3 harness/verify.py out/test.mp4
```

`harness <out.mp4> <h264|hevc> <mode> <frames> [width height fps]`, modes:

| mode | what it checks |
|---|---|
| `on` | picture + audio; `verify.py` checks orientation, colours, frame order, fade and A/V sync |
| `off` | no audio track |
| `stall` | audio track enabled but no audio ever arrives: padded with silence, no deadlock (`--silent-audio`) |
| `ahead` | last third of the frames has audio but no picture: finishes, audio trimmed to the video (`--frames 2N/3 --bar-frames N`) |
| `noframes` | audio but no picture at all: fails fast with "No frames were recorded" |
| `cancel` | cancel mid-render: returns at once and deletes the partial file |

Every frame the harness also checks that each GL state cocos2d caches is restored, including
the attribute enables of VAO 0 while another VAO is bound (`ccGLEnableVertexAttribs`).

The simulator's software GLES cannot use `CVOpenGLESTextureCache`, so it always exercises
the `glReadPixels` fallback; the zero-copy path runs on devices only.

## Known limitations

- Rendering is only possible in a real level (`PlayLayer`), not in editor playtest, same as Silicate.
- If the window size changes during a render (iPad Split View), the old size is restored
  afterwards. Leave the game full screen while rendering.
- The game is muted while it renders (FMOD runs non-realtime); enable *Audio Preview* to hear
  the captured audio.
- iOS stops the hardware encoder in the background, so switching apps ends the render.

## License

GPL-3.0-only, see `LICENSE`. The renderer is derived from Silicate 1.1.0
(Copyright (C) 2026 peony and contributors, GPL-3.0). Silicate releases after 1.1.0 use a
"view only" license and none of their code is used here. If you distribute this mod you
must make its complete source available under the GPL-3.0.
