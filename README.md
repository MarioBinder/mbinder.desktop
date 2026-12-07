# mbinder.desktop

[Deutsch](README.de.md)

![Display settings showing four monitors](docs/overview.png)

Display settings for Omarchy and Hyprland. Drag the monitor tiles to arrange them, then select a monitor to change its resolution or refresh rate. **Identify monitors** shows each monitor's number and connector on the physical display for five seconds.

Open **Manage profiles** to create, rename, duplicate or delete a layout. A new profile starts with your current arrangement. You can edit a saved profile when its monitors are disconnected and activate it when they return.

**Apply** or **Activate** previews a layout for 15 seconds. **Keep** confirms it. If you cancel or the timer expires, Hyprland restores the previous arrangement. **Save profile** stores edits for later.

## Profile management

![The Home and Work profiles in the profile manager](docs/profile-management.png)

![New profile dialog for saving the current monitor arrangement](docs/new-profile.png)

## Requirements

- Omarchy 4.6 with Lua-based Hyprland 0.57 or newer. Tested with Hyprland 0.57.2.
- Qt 6 Base, Declarative and Wayland, LayerShellQt, a C++20 compiler, `qmake6` and `make`. The tests also need Lua and Python 3.

## Build and install

```sh
git clone https://github.com/MarioBinder/mbinder.desktop.git
cd mbinder.desktop
./bin/build
./bin/test
./integration/setup install --dry-run
./bin/install --user
```

Open `mbinder.desktop` from the Omarchy app launcher. Use `./bin/install` to build and install a system-wide Arch package. Both installers back up the Hyprland configuration before adding the Lua module and reloading Hyprland. Profile data lives in `${XDG_STATE_HOME:-$HOME/.local/state}/mbinder.desktop/profiles.tsv`.

To remove the integration, run `setup uninstall` in `/usr/share/mbinder.desktop/integration` for a system installation or `${XDG_DATA_HOME:-$HOME/.local/share}/mbinder.desktop/integration` for a user installation, then run `hyprctl reload`. Saved profiles stay in the state directory.

## Import Home and Work

If you used the old Home and Work setup, open **Manage profiles** and choose **Import old profiles**. Review the saved layouts and the monitor rules from your old Lua profile before confirming. The import needs Lua 5.4 and Python 3. It backs up the old files before it takes over.

For a command-line preview, run `./integration/setup import-legacy --dry-run` from the source directory. Run `./integration/setup import-legacy` to confirm. The import carries forward the existing `Super + Alt + P` binding. It tests the next saved profile and asks you to keep it. You can also bind `mbinder.desktop --next-profile` to a key of your choice in Hyprland.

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
