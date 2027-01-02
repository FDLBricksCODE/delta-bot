# Delta Bot
Macro bot for Geometry Dash 2.2091 (Geode 6.2.1).

## Build
- Local: install the Geode CLI and SDK 6.2.1, change `id` and `developer` in mod.json, then run `geode build`.
- No toolchain: push this folder to a GitHub repo and download the artifact from the Actions tab.

## Use
- Open with the **DB** button (main menu / pause menu) or **F8**.
- **Record** restarts the level. Practice mode is supported; respawning trims the macro to the checkpoint.
  After a respawn, press the button again (held inputs are released).
- Finishing a level while recording auto-saves a `.deltabot` file.
- **Frame stepper**: press **V** or the on-screen Step button.
- **CBF botting** (checkbox on the Bot tab) records where inside each tick you clicked. It applies to new
  recordings; a CBF `.deltabot` always plays back with CBF timing. It cannot be saved as GDR2.
  With Safe mode on, CBF recording attempts do not save progress.
- If the Click Between Frames mod is installed, turn on its Soft Toggle while botting.

## Formats
`.deltabot`, `.gdr2` and `.gdr.json`. Only `.deltabot` can hold CBF timing.

## Limits
- Macros recorded on 2.2081 load, but may desync on 2.2091.
- No TPS bypass on macOS (240 TPS only).
- Inputs only, no position correction, so some levels can desync.
- TPS bypass is 240 to 1000 and runs one game update per tick, so high values cost FPS.
- GDR2 files from other bots may need the "Playback frame offset" setting.
