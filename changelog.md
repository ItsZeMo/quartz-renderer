# Changelog

## v0.2.0
- Ported to Geode v6.0.0 and Geometry Dash 2.2091 on iOS.
- Updated `PlayLayer::init` hook signature for GD 2.2091.
- Updated the `FMOD::System::update` iOS static hook offset for GD 2.2091 (`0x5f0498`).
- Migrated filesystem usage from `std::filesystem` to `asp::fs`.
- Removed the obsolete GD 2.2081 `fmod.h` CMake workaround.
- Updated developer metadata to `zemo` (`zemo.quartz-renderer`).

## v0.1.2
- Fixed the game staying zoomed in after a render was armed or stopped. iOS GD
  sets its screen up differently at launch than CCDirector::updateScreenScale
  does, so recomputing the original layout (Silicate's approach, fine on PC)
  was wrong on iOS. The screen layout and the shader layer are now captured
  before the first change and restored exactly.
- Fixed renders recording no frames: FMOD was switched to non-realtime mixing
  as soon as the render was armed, while GD still waits for its music before
  the attempt starts. FMOD is now switched on the first recorded frame.
- The log now shows the screen and render layouts ("[view] ...") for support.

## v0.1.1
- Fixed a crash when opening the notification centre or leaving the app. The
  mod hooked AppDelegate::applicationWillResignActive, which on iOS is a single
  4-byte branch to AppDelegate::pauseGame; the hook overwrote pauseGame. The
  render is now stopped through UIApplicationWillResignActiveNotification.
- Added tools/check_hooks.py, which flags hooks on functions too small to patch.

## v0.1.0
- Initial iOS port of the Silicate 1.1.0 renderer (GPL-3.0).
- VideoToolbox H.264 / HEVC encoding, AAC audio, MP4 / MOV output.
- Off-screen capture into IOSurface pixel buffers with a glReadPixels fallback.
- Offline FMOD audio capture locked to the video clock.
- Fade in / out, after-end time, render volumes, video name templates, auto exit.
- Works with macros from any bot; keeps the render delta exact even with a speedhack on.
- Fixed: the capture pass no longer touches VAO 0, which desynced cocos2d's
  attribute cache and could make sprites draw without texture coordinates.
- Fixed: the encoder could hang (100% CPU) when audio arrived without any video,
  or when the audio ran past the last video frame at the end of a render.
- Fixed: the encoder worker waits for events instead of spinning while the
  writer is busy.
- The audio clock keeps pace with the video even if FMOD skips the capture DSP
  or the engine update does not mix.
- The first normal frame after rendering starts from a zero delta time.
