"""Read the old monitor files and prepare a data-only profile store."""

import json
import math
import re
import resource
import subprocess
import sys
from dataclasses import dataclass
from pathlib import Path


CONNECTOR = re.compile(r"[A-Za-z0-9][A-Za-z0-9_.-]{0,63}")
BUILTIN = re.compile(r"(?:eDP|LVDS)-[0-9]+")
MODE = re.compile(r"([1-9][0-9]{0,4})x([1-9][0-9]{0,4})@([0-9]{1,4}(?:\.[0-9]{1,5})?)(?:Hz)?")
POSITION = re.compile(r"(-?[0-9]+)x(-?[0-9]+)")
SERIAL = re.compile(r"[A-Za-z0-9._-]{5,128}")


@dataclass(frozen=True)
class Rule:
    selector: str
    mode: str
    position: str
    scale: str
    transform: str
    disabled: str

    def matches(self, connector, description):
        if self.selector.startswith("desc:"):
            return description.startswith(self.selector[5:])
        return self.selector == connector


@dataclass(frozen=True)
class Geometry:
    connector: str
    description: str
    serial: str
    mode: str
    x: int
    y: int


def read(path, limit):
    with path.open("rb") as handle:
        content = handle.read(limit + 1)
    if len(content) > limit:
        raise ValueError(f"Datei ist zu groß: {path.name}")
    return content.decode("utf-8")


def text_field(value):
    if len(value.encode("utf-8")) > 512 or any(ord(char) < 32 or ord(char) == 127 for char in value):
        raise ValueError("Ein Monitorname enthält unzulässige Zeichen.")
    return value


def mode_key(value):
    match = MODE.fullmatch(value)
    if not match or int(match[1]) > 65535 or int(match[2]) > 65535 or float(match[3]) <= 0:
        raise ValueError(f"Ungültiger gespeicherter Modus: {value}")
    return f"{match[1]}x{match[2]}@{float(match[3]):.2f}"


def coordinates(x, y):
    result = int(x), int(y)
    if any(abs(value) > 10_000_000 for value in result):
        raise ValueError("Eine gespeicherte Monitorposition liegt außerhalb des gültigen Bereichs.")
    return result


def read_layout(path):
    if not path.exists():
        return []
    lines = read(path, 128 * 1024).splitlines()
    if not lines or lines[0] != "mbinder.desktop 1" or len(lines) > 257:
        raise ValueError(f"Unbekanntes Layoutformat: {path.name}")
    geometries = {}
    for line in lines[1:]:
        connector, description, serial, mode, x, y = line.split("\t")
        if not CONNECTOR.fullmatch(connector):
            raise ValueError(f"Ungültiger Monitoranschluss: {connector}")
        description = text_field(bytes.fromhex(description).decode("utf-8"))
        serial = text_field(bytes.fromhex(serial).decode("utf-8"))
        identity = connector, description, serial
        if identity in geometries:
            raise ValueError(f"Doppelter Monitor in {path.name}: {connector}")
        geometries[identity] = Geometry(*identity, mode_key(mode), *coordinates(x, y))
    return list(geometries.values())


def sandbox_limits():
    resource.setrlimit(resource.RLIMIT_AS, (64 * 1024 * 1024,) * 2)
    resource.setrlimit(resource.RLIMIT_CPU, (2, 2))


def inspect(source, kind, profile):
    sandbox = Path(__file__).with_name("inspect-legacy.lua")
    result = subprocess.run(
        ["lua", "-E", sandbox, source, kind, profile], capture_output=True, text=True,
        timeout=3, preexec_fn=sandbox_limits,
    )
    if result.returncode:
        first_error = result.stderr.splitlines()[0] if result.stderr else "Lua-Regeln konnten nicht gelesen werden."
        raise ValueError(first_error)
    rules = {}
    for line in result.stdout.splitlines():
        selector, *fields = line.split("\t")
        previous = rules.pop(selector, ("",) * 5)
        rules[selector] = tuple(value or original for value, original in zip(fields, previous, strict=True))
    return [Rule(selector, *fields) for selector, fields in rules.items()]


def live_outputs():
    try:
        result = subprocess.run(["hyprctl", "-j", "monitors", "all"], capture_output=True, check=True, timeout=2)
        outputs = json.loads(result.stdout)
        return outputs if isinstance(outputs, list) and all(isinstance(item, dict) for item in outputs) else []
    except (OSError, ValueError, subprocess.SubprocessError):
        return []


def match_live(output, live):
    exact = [entry for entry in live if entry.get("description") == output.description and entry.get("serial") == output.serial]
    if len(exact) == 1:
        return exact[0]
    return next((entry for entry in exact if entry.get("name") == output.connector), {})


def metadata(output, base, extra, live, notices):
    observed = match_live(output, live)
    properties = {}
    for rule in [*base, *extra]:
        if not rule.selector or rule.matches(output.connector, output.description):
            for name in ("scale", "transform", "disabled"):
                value = getattr(rule, name)
                if value:
                    properties[name] = value
    scale = properties.get("scale")
    if not scale or scale == "auto":
        scale = observed.get("scale")
    enabled = properties.get("disabled") != "1"
    if scale is None:
        scale = 1
        if enabled:
            notices.add(f"Skalierung für {output.description or output.connector} war nicht gespeichert. Vorschlag: 1.")
    scale = float(scale)
    transform = int(properties.get("transform", observed.get("transform", 0)))
    if not math.isfinite(scale) or not 0.1 <= scale <= 20 or not 0 <= transform <= 7:
        raise ValueError(f"Ungültige Skalierung oder Ausrichtung: {output.connector}")
    model = text_field(observed.get("model") or output.description)
    available = {mode_key(mode) for mode in observed.get("availableModes", [])}
    if output.mode:
        available.add(output.mode)
    return model, scale, transform, enabled, [mode + "Hz" for mode in sorted(available)]


def rule_geometry(rule, saved, live, fallback_name):
    candidates = [entry for entry in saved if rule.matches(entry.connector, entry.description)]
    connected = [entry for entry in live if rule.matches(entry.get("name", ""), entry.get("description", ""))]
    if len(candidates) > 1 or len(connected) > 1:
        raise ValueError(f"Monitorregel ist mehrdeutig: {rule.selector}")
    if candidates:
        return candidates[0]

    if connected:
        entry = connected[0]
        connector, description, serial = entry["name"], entry.get("description", ""), entry.get("serial", "")
    elif rule.selector.startswith("desc:"):
        connector, description = fallback_name, rule.selector[5:]
        words = description.rsplit(" ", 1)
        if len(words) != 2 or not SERIAL.fullmatch(words[1]):
            raise ValueError(f"Für die Regel ohne Seriennummer fehlt die Zuordnung: {rule.selector}")
        serial = words[1]
    elif CONNECTOR.fullmatch(rule.selector):
        connector, description, serial = rule.selector, "", ""
    else:
        raise ValueError(f"Unbekannter Monitorausdruck: {rule.selector}")

    position = POSITION.fullmatch(rule.position)
    if rule.disabled != "1" and not position:
        raise ValueError(f"Für {rule.selector} fehlt eine feste Position im Altprofil.")
    mode = mode_key(rule.mode) if rule.mode else ""
    if rule.disabled != "1" and not mode:
        raise ValueError(f"Für {rule.selector} fehlt ein fester Modus im Altprofil.")
    return Geometry(connector, text_field(description), text_field(serial), mode, *(coordinates(*position.groups()) if position else (0, 0)))


def builtin_work_layout(base, saved, work_rules, live, active):
    inherited = []
    for shared in base:
        connector = shared.selector
        if not BUILTIN.fullmatch(connector) or shared.disabled == "1":
            continue
        if any(output.connector == connector for output in saved["work"]):
            continue

        home = [output for output in saved["home"] if output.connector == connector]
        connected = [output for output in live if output.get("name") == connector]
        if len(home) > 1 or len(connected) > 1 or not (home or connected):
            continue
        observed = connected[0] if connected else {}
        previous = home[0] if home else None
        description = observed.get("description", previous.description if previous else "")
        serial = observed.get("serial", previous.serial if previous else "")
        if any(rule.matches(connector, description) for rule in work_rules):
            continue

        effective = next(rule for rule in reversed(base) if rule.matches(connector, description))
        position = POSITION.fullmatch(effective.position)
        if effective.disabled == "1" or not position:
            continue

        available = [mode_key(mode) for mode in observed.get("availableModes", [])]
        fallback_modes = []
        if previous and (previous.description, previous.serial) == (description, serial):
            fallback_modes.append(previous.mode)
        if observed.get("width", 0) > 0 and observed.get("height", 0) > 0 and observed.get("refreshRate", 0) > 0:
            observed_mode = mode_key(f"{observed['width']}x{observed['height']}@{observed['refreshRate']:.2f}")
            fallback_modes.insert(0 if active == "work" else len(fallback_modes), observed_mode)
        if MODE.fullmatch(effective.mode):
            candidates = [mode_key(effective.mode)]
        elif re.fullmatch(r"[0-9]+x[0-9]+", effective.mode):
            candidates = [mode for mode in [*fallback_modes, *available] if mode.startswith(effective.mode + "@")]
        elif effective.mode in {"", "preferred"}:
            candidates = [*fallback_modes, *available]
        else:
            continue

        for mode in candidates:
            if available and mode not in available:
                continue
            geometry = Geometry(connector, text_field(description), text_field(serial), mode,
                                *coordinates(*position.groups()))
            _, scale, _, enabled, _ = metadata(geometry, base, work_rules, live, set())
            width, height = (int(value) / scale for value in MODE.fullmatch(mode).groups()[:2])
            if enabled and all(abs(size - round(size)) < 0.001 for size in (width, height)):
                inherited.append(geometry)
                break
    return inherited


def profile_rows(profile, saved, extra, base, live, fallbacks, notices):
    geometries = list(saved)
    for rule in extra:
        output = rule_geometry(rule, saved, live, fallbacks[rule.selector])
        if output not in geometries:
            geometries.append(output)
    for output in geometries:
        model, scale, transform, enabled, modes = metadata(output, base, extra, live, notices)
        yield "\t".join(("output", profile, output.connector, hex_text(output.description), hex_text(output.serial),
                         hex_text(model), output.mode if enabled else "", str(output.x), str(output.y),
                         str(scale), str(transform), "1" if enabled else "0", ",".join(modes)))


def hex_text(value):
    return value.encode("utf-8").hex()


def convert(config, legacy, import_rules):
    active = read(legacy / "aktiv", 64).strip("\n")
    if active == "arbeit":
        active = "work"
    if active not in {"home", "work"}:
        raise ValueError("Das aktive Altprofil ist unbekannt.")

    work_file = legacy / "mbinder.desktop-work.tsv"
    if not work_file.exists():
        work_file = legacy / "mbinder.desktop-arbeit.tsv"
    saved = {"home": read_layout(legacy / "mbinder.desktop-home.tsv"), "work": read_layout(work_file)}
    module = config / "monitor-profiles.lua"
    policies = {"home": [], "work": []}
    if import_rules:
        policies = {name: inspect(module, "profile", name) for name in policies}
        older_work = inspect(module, "profile", "arbeit")
        if policies["work"] == policies["home"]:
            policies["work"] = older_work
        elif older_work != policies["home"] and policies["work"] != older_work:
            raise ValueError("Die alten Kennungen work und arbeit lösen verschiedene Monitorregeln aus.")

    notices = set()
    base_file = config / "monitors.lua"
    base = []
    if base_file.exists():
        try:
            base = inspect(base_file, "base", active)
        except ValueError:
            notices.add("Die allgemeinen Monitorregeln bleiben in Hyprland. Im Import konnte daraus keine Skalierung gelesen werden.")
    live = live_outputs()
    selectors = sorted({rule.selector for rules in policies.values() for rule in rules})
    fallbacks = {name: f"legacy-{index}" for index, name in enumerate(selectors, 1)}
    inherited_work = builtin_work_layout(base, saved, policies["work"], live, active)
    result = ["mbinder.desktop profiles 1", f"active\t{active}"]
    totals = {}
    for profile, name in (("home", "Home"), ("work", "Work")):
        result.append(f"profile\t{profile}\t{hex_text(name)}")
        layout = saved[profile] if profile == "home" else [*saved[profile], *inherited_work]
        rows = list(profile_rows(profile, layout, policies[profile], base, live, fallbacks, notices))
        result.extend(rows)
        totals[profile] = len(rows)
    return "\n".join(result) + "\n", active, saved, policies, inherited_work, totals, notices


def main():
    config, legacy = map(Path, sys.argv[1:3])
    output = Path(sys.argv[4]) if len(sys.argv) > 4 else None
    try:
        store, active, saved, policies, inherited_work, totals, notices = convert(config, legacy, sys.argv[3] == "true")
        if output:
            output.write_text(store, encoding="utf-8")
        print(f"Importiert werden Home und Work. Aktives Profil: {active.capitalize()}.")
        for profile in ("home", "work"):
            print(f"{profile.capitalize()}: {len(saved[profile])} gespeicherte Monitorlayouts, {len(policies[profile])} persönliche Monitorregeln, {totals[profile]} Monitore im Import.")
            for rule in policies[profile]:
                details = "deaktiviert" if rule.disabled == "1" else " ".join(filter(None, (rule.mode, rule.position, rule.scale)))
                print(f"  {rule.selector.removeprefix('desc:')}: {details}")
            if profile == "work":
                for output in inherited_work:
                    print(f"  {output.connector}: {output.mode} {output.x}x{output.y} aus der gemeinsamen Monitorregel")
        for notice in sorted(notices):
            print(notice)
    except (OSError, ValueError, subprocess.SubprocessError) as failure:
        print(f"Import der Monitorprofile fehlgeschlagen: {failure}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
