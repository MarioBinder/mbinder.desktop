# mbinder.desktop

[Deutsch](README.de.md)

![Display settings showing four monitors](docs/overview.png)

Display settings for Omarchy and Hyprland. Drag the monitor tiles to arrange them, then select a monitor to change its resolution or refresh rate. **Identify monitors** shows each monitor's number and connector on the physical display for five seconds.

**Apply** previews your changes for 15 seconds. **Keep** saves them to the active profile. If you cancel or the timer expires, Hyprland reloads the previous layout. The buttons in the app use the same Home and Work profile switch as `Super + Alt + P`.

## Requirements

- Omarchy with Lua-based Hyprland. Developed and tested with Hyprland 0.56.2.
- Qt 6 Base, Declarative and Wayland, LayerShellQt, a C++20 compiler, `qmake6` and `make`. The tests also need Lua and Python 3.
- An existing `~/.local/bin/monitorprofil` helper that accepts `home` and `work`. The helper writes the active profile to `aktiv` and shares the `lock` file with the app under `${XDG_STATE_HOME:-$HOME/.local/state}/monitorprofile`.
- A `hyprland.lua` that loads `default.hypr.omarchy`, `hypr.monitors` and `hypr.monitor-profiles` in that order. The installer uses those `require` lines to attach to the existing profile setup.

## Build and install

```sh
git clone https://github.com/MarioBinder/mbinder.desktop.git
cd mbinder.desktop
./bin/build
./bin/test
./integration/setup install --dry-run
./bin/install --user
```

Open `mbinder.desktop` from the Omarchy app launcher. Use `./bin/install` to build and install a system-wide Arch package. Both installers back up the Hyprland configuration before inserting the Lua module and reloading Hyprland.

Saved layouts are in `mbinder.desktop-home.tsv` and `mbinder.desktop-work.tsv` in the same profile directory as `aktiv`. The app also reads Work layouts saved by earlier versions. To remove the Lua integration, run `setup uninstall` in `/usr/share/mbinder.desktop/integration` for a system installation or `${XDG_DATA_HOME:-$HOME/.local/share}/mbinder.desktop/integration` for a user installation, then run `hyprctl reload`.

## Keyboard shortcuts

| Key | Action |
| --- | --- |
| Arrow keys | Move the focused monitor by one pixel |
| Shift + arrow keys | Move the focused monitor by ten pixels |
| Space | Apply the layout while the diagram has focus |
| Ctrl + Z | Undo a change |
| Ctrl + Shift + Z | Redo a change |
| Esc | Revert the preview |
| Q | Close the window |
| ? | Show keyboard shortcuts |
