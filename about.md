# Quartz Renderer

A frame-perfect **internal video renderer for Geometry Dash on iOS**.

Quartz is a port of the renderer from the [Silicate](https://geode-sdk.org/mods/peony.silicate) bot
(version 1.1.0, GPL-3.0) to iOS. Only the renderer was ported, not the bot, so it records
whatever happens in the level: your own gameplay or a macro played by **any** bot
(Eclipse, Astral, xdBot, ...).

## How it works

While rendering, the game is advanced by exactly `1 / FPS` seconds per video frame, the level
is drawn off-screen at the output resolution, and the frames go to the iOS hardware encoder
(H.264 or HEVC). The game audio is mixed offline by FMOD, so music and sound effects stay in sync
with the picture no matter how fast or slow your device renders.

## Usage

1. Set the resolution, FPS, bitrate and codec in the mod settings.
2. Load your macro in your bot and enable playback.
3. Arm the renderer:
   - on the level page, tap the **record** button, then press Play; or
   - in the pause menu, tap the **record** button and choose **Restart & Record** or **Record Here**.
4. The video is saved to the `videos` folder in this mod's save directory. When
   *Share When Done* is on, the share sheet opens so you can save it to Files or Photos.

Tip: turn off speedhack and any frame-stepping feature in your bot while rendering.

## Credits

- Original renderer: **Silicate** by peony and contributors (GPL-3.0, version 1.1.0).
- This port is distributed under the GPL-3.0. Its source code must stay available.
