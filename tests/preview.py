#!/usr/bin/env python3
"""Exercise the detached preview worker without touching a Hyprland session."""

import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time


BASELINE = [{
    "name": "DP-1",
    "description": "Test Display 123",
    "serial": "123",
    "width": 1920,
    "height": 1080,
    "refreshRate": 59.951,
    "x": 0,
    "y": 0,
    "disabled": False,
    "scale": 1,
    "transform": 0,
    "mirrorOf": "none",
    "availableModes": ["1920x1080@59.95Hz", "1920x1080@74.93Hz"],
}]
BASELINE.append(BASELINE[0] | {"name": "DP-2", "description": "Test Display 124", "serial": "124", "x": 1920})
LAYOUT_HEADER = "mbinder.desktop 1\n"
PROFILE_HEADER = "mbinder.desktop profiles 1\n"
SCENARIOS = {
    "keep": "Confirm and reload a saved layout",
    "cancel": "Cancel the preview",
    "disconnect": "Roll back after the UI process exits",
    "switch": "Reject save after another profile becomes active",
    "reject-new-file": "Remove an unverified new layout file",
    "restore-existing": "Restore an existing layout file after save fails",
    "work-legacy-keep": "Save the legacy work layout under the canonical name",
    "work-canonical-keep": "Prefer the canonical work layout when both files exist",
    "work-reject-save": "Fall back to the untouched legacy work layout after save fails",
    "work-legacy-race": "Reject save if the legacy work layout changed during preview",
    "work-canonical-race": "Reject save if the canonical work layout appeared during preview",
    "managed-keep": "Activate a managed profile and disable a secondary display",
    "managed-cancel": "Cancel a managed activation without changing the active profile",
    "managed-disconnect": "Restore the managed layout when the UI exits",
    "managed-race": "Reject activation when the managed store changes",
    "managed-all-off": "Refuse a profile that would turn off all connected displays",
    "managed-update-keep": "Update a managed profile without losing its disconnected display",
    "managed-delete": "Delete the active profile only after confirming Standard",
    "timeout": "Roll back after the confirmation timeout",
}


def apply_layout(text, outputs):
    if not text.startswith(LAYOUT_HEADER):
        raise ValueError(f"Invalid layout payload: {text!r}")
    for line in text.splitlines()[1:]:
        name, _, _, mode, x, y = line.split("\t")
        output = next((out for out in outputs if out["name"] == name), None)
        if output is None:
            continue
        resolution, hz = mode.split("@")
        width, height = resolution.split("x")
        # The real compositor reports the current rate more precisely than in the mode list.
        refresh = 59.951 if hz == "59.95" else float(hz)
        output.update(width=int(width), height=int(height), refreshRate=refresh, x=int(x), y=int(y))


def write_live(live, outputs):
    temporary = live.with_suffix(".tmp")
    temporary.write_text(json.dumps(outputs))
    temporary.replace(live)


def managed_rows(text, outputs):
    active = text.splitlines()[1].split("\t")[1]
    for line in text.splitlines()[2:]:
        row = line.split("\t")
        if row[0] != "output" or row[1] != active:
            continue
        found = next((out for out in outputs if out["name"] == row[2]), None)
        if found is None:
            continue
        _, _, _, _, _, _, mode, x, y, scale, transform, enabled, _ = row
        found["disabled"] = enabled == "0"
        if not found["disabled"]:
            resolution, rate = mode.split("@")
            width, height = resolution.split("x")
            found.update(width=int(width), height=int(height), x=int(x), y=int(y),
                         refreshRate=59.951 if rate == "59.95" else float(rate),
                         scale=float(scale), transform=int(transform))


def mock_hyprctl(arguments):
    state = Path(os.environ["XDG_STATE_HOME"])
    live = state / "live.json"
    profile_root = state / "monitorprofile"
    store = state / "mbinder.desktop" / "profiles.tsv"
    pending = store.with_name("preview.tsv")
    with (state / "calls").open("a") as log:
        print(arguments, file=log)

    if arguments == ["-j", "monitors", "all"]:
        print(live.read_text())
    elif arguments == ["repl", "mbinder_desktop.preview_token()"]:
        print(pending.read_text().splitlines()[1].split("\t")[2])
    elif arguments[:1] == ["eval"]:
        script = re.fullmatch(r"mbinder_desktop\.preview\(\[=\[\n(.*)\]=\]\)", arguments[1], re.DOTALL)
        if not script:
            raise ValueError(f"Unexpected Lua argument: {arguments[1]!r}")
        if len(script[1].splitlines()) != 2:
            raise ValueError("The preview must apply a rule only for the changed display")
        outputs = json.loads(live.read_text())
        apply_layout(script[1], outputs)
        write_live(live, outputs)
        print("ok")
    elif arguments == ["reload"]:
        if pending.exists() or store.exists():
            outputs = json.loads((state / "base.json").read_text())
            text = pending.read_text().split("\n", 2)[2] if pending.exists() else store.read_text()
            managed_rows(text, outputs)
            write_live(live, outputs)
            print("ok")
            return
        profile_file = profile_root / "aktiv"
        profile = profile_file.read_text().strip() if profile_file.exists() else "home"
        if profile == "arbeit":
            profile = "work"
        layout = profile_root / f"mbinder.desktop-{profile}.tsv"
        if profile == "work" and not layout.exists():
            layout = profile_root / "mbinder.desktop-arbeit.tsv"
        outputs = json.loads((state / "base.json").read_text())
        if layout.exists():
            text = layout.read_text()
            if not (os.getenv("REJECT_PREVIEW_MODE") and "@74.93\t" in text):
                apply_layout(text, outputs)
        write_live(live, outputs)
        print("ok")
    elif arguments == ["-j", "configerrors"]:
        print('[""]')
    else:
        raise ValueError(f"Unexpected hyprctl arguments: {arguments!r}")


def profile_row(output, mode, x, enabled):
    return "\t".join(("output", "desk", output["name"], output["description"].encode().hex(), output["serial"].encode().hex(),
                      "", mode, str(x), "0", "1", "0", "1" if enabled else "0", ",".join(output["availableModes"]))) + "\n"


def verify_managed(root, scenario):
    state = root / scenario
    managed = state / "mbinder.desktop"
    managed.mkdir(parents=True)
    store = managed / "profiles.tsv"
    active = "desk" if scenario in ("managed-delete", "managed-update-keep") else ""
    first, second = BASELINE
    disabled = scenario == "managed-all-off"
    update = scenario == "managed-update-keep"
    first_mode, position = ("1920x1080@59.95", 0) if update else ("1920x1080@74.93", -50)
    offline = profile_row(second | {"name": "DP-8", "description": "Offline 555", "serial": "555"}, "1920x1080@59.95", 4500, True)
    original = PROFILE_HEADER + f"active\t{active}\nprofile\tdesk\t4465736b\n"
    original += profile_row(first, "" if disabled else first_mode, position, not disabled)
    original += profile_row(second, "1920x1080@59.95" if update else "", 1920, update) + offline
    store.write_text(original)
    outputs = [display.copy() for display in BASELINE]
    if active:
        managed_rows(original, outputs)
    (state / "base.json").write_text(json.dumps(BASELINE))
    live = state / "live.json"
    write_live(live, outputs)
    environment = os.environ | {"XDG_STATE_HOME": str(state), "PATH": f"{root}:{os.environ['PATH']}",
                                "HYPRLAND_INSTANCE_SIGNATURE": "test-instance"}
    result = subprocess.run([root / "preview-test", scenario], env=environment,
                            capture_output=True, timeout=23, text=True)
    try:
        assert result.returncode == 0, (result.returncode, result.stdout, result.stderr)
        assert result.stdout.startswith("ready\n") == (scenario != "managed-all-off"), result.stdout
        deadline = time.monotonic() + 4
        if scenario == "managed-disconnect":
            while time.monotonic() < deadline and ((managed / "preview.tsv").exists() or json.loads(live.read_text()) != BASELINE):
                time.sleep(0.05)
        assert not (managed / "preview.tsv").exists()
        if scenario in ("managed-keep", "managed-update-keep"):
            assert "active\tdesk\n" in store.read_text() and offline in store.read_text()
            first, second = json.loads(live.read_text())
            assert (first["x"], first["refreshRate"]) == (-50, 74.93), first
            assert second["disabled"] == (scenario == "managed-keep"), second
        elif scenario == "managed-delete":
            assert store.read_text() == PROFILE_HEADER + "active\t\n"
            assert json.loads(live.read_text()) == BASELINE
        else:
            assert store.read_text() == (original.replace("4465736b", "4e6577") if scenario == "managed-race" else original)
            assert json.loads(live.read_text()) == BASELINE
    except Exception:
        log = state / "calls"
        if log.exists():
            print(log.read_text(), file=sys.stderr)
        raise


def verify_scenario(root, scenario):
    state = root / scenario
    state.mkdir()
    files = state / "monitorprofile"
    files.mkdir()
    profile = "work" if scenario.startswith("work-") else "home"
    saved_layout = files / f"mbinder.desktop-{profile}.tsv"
    legacy_layout = files / "mbinder.desktop-arbeit.tsv"
    output = BASELINE[0]
    existing_layout = LAYOUT_HEADER + "\t".join((
        output["name"], output["description"].encode().hex(), output["serial"].encode().hex(),
        "1920x1080@59.95", "0", "0\n",
    ))
    offline_row = "DP-8\t4f66666c696e65\t313030\t1920x1080@60.00\t4000\t0"
    canonical_offline_row = "DP-7\t4f66666c696e65\t313031\t1920x1080@60.00\t5000\t0"
    legacy_text = existing_layout + offline_row + "\n"
    if scenario == "work-canonical-keep":
        legacy_text = "obsolete\n" * 32_768
    if profile == "work":
        raw_profile = "work" if scenario == "work-canonical-keep" else "arbeit"
        (files / "aktiv").write_text(raw_profile + "\n")
        legacy_layout.write_text(legacy_text)
    if scenario == "work-canonical-keep":
        saved_layout.write_text(existing_layout + canonical_offline_row + "\n")
    if scenario == "restore-existing":
        saved_layout.write_text(existing_layout)
    if scenario == "keep":
        saved_layout.write_text(LAYOUT_HEADER + offline_row + "\n")
    (state / "base.json").write_text(json.dumps(BASELINE))
    live = state / "live.json"
    live.write_text(json.dumps(BASELINE))

    environment = os.environ | {"XDG_STATE_HOME": str(state), "PATH": f"{root}:{os.environ['PATH']}"}
    environment.pop("HYPRLAND_INSTANCE_SIGNATURE", None)
    environment.pop("REJECT_PREVIEW_MODE", None)
    if scenario in ("reject-new-file", "restore-existing", "work-reject-save"):
        environment["REJECT_PREVIEW_MODE"] = "1"
    result = subprocess.run([root / "preview-test", scenario, profile], env=environment,
                            capture_output=True, timeout=23, text=True)
    try:
        assert result.returncode == 0, (result.returncode, result.stdout, result.stderr)
        assert result.stdout.startswith("ready\n"), result.stdout
        if scenario == "disconnect":
            deadline = time.monotonic() + 4
            while time.monotonic() < deadline and json.loads(live.read_text()) != BASELINE:
                time.sleep(0.05)
        if scenario == "keep" or scenario.endswith("-keep"):
            actual, sibling = json.loads(live.read_text())
            assert (actual["x"], actual["refreshRate"]) == (-50, 74.93), actual
            assert sibling == BASELINE[1], sibling
            rows = {line.split("\t")[0]: line for line in saved_layout.read_text().splitlines()[1:]}
            assert rows["DP-1"].endswith("1920x1080@74.93\t-50\t0"), rows
            assert rows["DP-2"].endswith("1920x1080@59.95\t1920\t0"), rows
            if scenario == "work-canonical-keep":
                assert rows["DP-7"] == canonical_offline_row and "DP-8" not in rows, rows
            else:
                assert rows["DP-8"] == offline_row, rows
        else:
            assert json.loads(live.read_text()) == BASELINE, live.read_text()
            if scenario == "restore-existing":
                assert saved_layout.read_text() == existing_layout
            elif scenario == "work-canonical-race":
                assert saved_layout.read_text() == LAYOUT_HEADER
            else:
                assert not saved_layout.exists()
        if scenario == "switch":
            assert (files / "aktiv").read_text() == "work\n"
        if profile == "work":
            expected_legacy = legacy_text
            if scenario == "work-legacy-race":
                expected_legacy += "DP-9\t\t\t1920x1080@60.00\t6000\t0\n"
            assert legacy_layout.read_text() == expected_legacy
    except Exception:
        log = state / "calls"
        if log.exists():
            print(log.read_text(), file=sys.stderr)
        raise


def main():
    source = Path(__file__).resolve()
    with tempfile.TemporaryDirectory(prefix="mbinder-preview-") as temporary:
        root = Path(temporary)
        mock = root / "hyprctl"
        shutil.copyfile(source, mock)
        mock.chmod(0o700)
        subprocess.run(["qmake6", source.with_suffix(".pro")], cwd=root, check=True)
        subprocess.run(["make", "-j" + os.environ.get("BUILD_JOBS", "4")], cwd=root, check=True)
        for scenario, description in SCENARIOS.items():
            verify = verify_managed if scenario.startswith("managed-") else verify_scenario
            verify(root, scenario)
            print(f"PASS {description}", flush=True)


if __name__ == "__main__":
    if Path(sys.argv[0]).name == "hyprctl":
        mock_hyprctl(sys.argv[1:])
    else:
        main()
