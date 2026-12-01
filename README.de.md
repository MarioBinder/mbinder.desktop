# mbinder.desktop

[English](README.md)

![Anzeigeeinstellungen mit vier Monitoren](docs/overview.png)

Anzeigeeinstellungen für Omarchy und Hyprland. Im App-Launcher nach `mbinder.desktop` suchen. Im Diagramm stehen Nummer und Anschluss der aktiven Monitore. Die Monitore lassen sich dort verschieben. Daneben stehen die Auflösungen und Bildwiederholraten des gewählten Monitors. „Monitore identifizieren“ blendet Nummer und Anschluss für fünf Sekunden auf den Bildschirmen ein.

„Übernehmen“ öffnet eine 15 Sekunden lange Vorschau. „Beibehalten“ speichert die Anordnung im aktiven Profil. Bei Zeitablauf oder Abbruch lädt Hyprland die gespeicherte Anordnung. Die Profilknöpfe und `Super + Alt + P` verwenden den vorhandenen Umschalter `monitorprofil`.

## Bauen und installieren

Die App setzt Omarchy mit Lua-basiertem Hyprland, die bestehenden Module `hypr.monitors` und `hypr.monitor-profiles` sowie den Profilumschalter `~/.local/bin/monitorprofil` voraus. Der Umschalter akzeptiert `home` und `work`. Für die Tests werden Lua und Python 3 benötigt.

```sh
./bin/build
./bin/test
./integration/setup install --dry-run
./bin/install
```

`./bin/install` baut und installiert ein lokales Arch-Paket. `./bin/install --user` installiert die App für das eigene Konto. Beide Varianten kopieren das Lua-Modul nach `~/.config/hypr/` und binden es in die vorhandene `hyprland.lua` ein. Die Einrichtung legt eine Sicherung an. Vorhandene Monitorprofile und der Umschalter werden weiterverwendet.

Die gespeicherten Werte liegen unter `${XDG_STATE_HOME:-$HOME/.local/state}/monitorprofile/mbinder.desktop-home.tsv` und `mbinder.desktop-work.tsv`. Die App liest auch Arbeitslayouts aus älteren Versionen. Bei systemweiter Installation entfernt `/usr/share/mbinder.desktop/integration/setup uninstall` die Lua-Anbindung. Bei einer Benutzerinstallation liegt der Befehl unter `${XDG_DATA_HOME:-$HOME/.local/share}/mbinder.desktop/integration/setup`. Danach Hyprland neu laden.

## Tastenkürzel

| Taste | Aktion |
| --- | --- |
| Pfeiltasten | Fokussierten Monitor um einen Pixel verschieben |
| Umschalt + Pfeiltasten | Fokussierten Monitor um zehn Pixel verschieben |
| Leertaste | Anordnung übernehmen, wenn das Diagramm den Fokus hat |
| Strg + Z | Änderung rückgängig machen |
| Strg + Umschalt + Z | Änderung wiederholen |
| Esc | Vorschau zurücksetzen |
| Q | Fenster schließen |
| ? | Tastenkürzel anzeigen |
