# mbinder.desktop

[English](README.md)

![Anzeigeeinstellungen mit vier Monitoren](docs/overview.png)

Anzeigeeinstellungen für Omarchy und Hyprland. Im App-Launcher nach `mbinder.desktop` suchen. Im Diagramm stehen Nummer und Anschluss der aktiven Monitore. Die Monitore lassen sich dort verschieben. Daneben stehen die Auflösungen und Bildwiederholraten des gewählten Monitors. „Monitore identifizieren“ blendet Nummer und Anschluss für fünf Sekunden auf den Bildschirmen ein.

Unter „Profile verwalten“ lassen sich Anordnungen anlegen, umbenennen, duplizieren und löschen. Ein neues Profil übernimmt die aktuelle Anordnung. Gespeicherte Profile können auch bearbeitet werden, wenn die zugehörigen Monitore gerade getrennt sind.

„Übernehmen“ und „Aktivieren“ starten eine Vorschau für 15 Sekunden. „Beibehalten“ bestätigt die Anordnung. Bei Zeitablauf oder Abbruch stellt Hyprland den vorherigen Stand wieder her. „Profil speichern“ legt Änderungen für später ab.

## Profilverwaltung

![Home und Work in der Profilverwaltung](docs/profile-management.png)

![Dialog zum Speichern der aktuellen Anordnung als neues Profil](docs/new-profile.png)

## Bauen und installieren

Die App braucht Omarchy 4.6 mit Lua-basiertem Hyprland ab 0.57. Getestet wurde mit Hyprland 0.57.2. Zum Bauen brauchst du Qt 6 Base, Declarative und Wayland, LayerShellQt, einen C++20-Compiler, `qmake6` und `make`. Die Tests brauchen zusätzlich Lua und Python 3.

```sh
./bin/build
./bin/test
./integration/setup install --dry-run
./bin/install
```

`./bin/install` baut und installiert ein lokales Arch-Paket. `./bin/install --user` installiert die App für das eigene Konto. Beide Varianten sichern die Hyprland-Konfiguration, binden das Lua-Modul ein und laden Hyprland neu. Die Profile liegen unter `${XDG_STATE_HOME:-$HOME/.local/state}/mbinder.desktop/profiles.tsv`.

Bei systemweiter Installation entfernt `/usr/share/mbinder.desktop/integration/setup uninstall` die Anbindung. Bei einer Installation für das eigene Konto liegt `setup` unter `${XDG_DATA_HOME:-$HOME/.local/share}/mbinder.desktop/integration`. Danach Hyprland mit `hyprctl reload` neu laden. Die gespeicherten Profile bleiben erhalten.

## Home und Work übernehmen

Wenn du bereits Home und Work nutzt, öffne „Profile verwalten“ und dann „Alte Profile importieren“. Die Vorschau zeigt die gespeicherten Anordnungen und die Monitorregeln aus deiner bisherigen Lua-Datei. Der Import braucht Lua 5.4 und Python 3 und legt vor der Übernahme eine Sicherung an.

Im Quellverzeichnis zeigt `./integration/setup import-legacy --dry-run` dieselbe Vorschau im Terminal. Mit `./integration/setup import-legacy` bestätigst du den Import. Eine vorhandene Belegung von `Super + Alt + P` testet danach das nächste gespeicherte Profil und fragt, ob du es behalten willst. Für eine eigene Tastenbelegung kannst du `mbinder.desktop --next-profile` in Hyprland hinterlegen.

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
