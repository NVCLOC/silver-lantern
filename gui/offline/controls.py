"""Build isolated faults. A baseline run and a behavioral failure are both required."""
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent
CORE = ["ui.c", "draw.c"]
CC = shlex.split(os.environ.get("CC", "cc"))
FLAGS = ["-Os", "-std=c99", "-Wall", "-Wextra", "-Wpedantic", "-Werror", "-I", str(ROOT)]

# Each edit must compile. Check the specific failed assertion so an unrelated
# crash or an unavailable tool cannot masquerade as a rejected control.
FAULTS = [
    ("stale input", "ui.c", "ticket != ui->ticket || (unsigned)key", "(unsigned)key",
     "ui.screen == UI_HOME && ui_draw"),
    ("locked edit", "ui.c", 'e.choices = 0;', 'e.choices = 2;', "e.choices == 0"),
    ("lost setting", "ui.c", "= ui->draft;\n            screen", "= 0;\n            screen",
     "ui.values[t][row] =="),
    ("missed repaint", "ui.c", "damage(ui, 61, 92);", "damage(ui, 61, 62);",
     "memcmp(lcd.fb, fresh.fb"),
    ("unbounded work", "ui.c", "n < 4 &&", "n < 8 &&", "ui.completed == 4 * i"),
    ("ignored sink refusal", "draw.c", "            return count;\n        }",
     "            continue;\n        }", "lcd.attempts == 13"),
    ("swapped nibble", "draw.c", "(p[pairs] & 240) | c", "(p[pairs] & 15) | (c << 4)",
     "pixel mismatch: home"),
    ("capture admits guest", "host.c", "s->capture == IDLE && ", "", 's.command("jump") == 0'),
    ("stock loses command", "host.c", "++s->commands;", 'if (strcmp(cmd, "cw")) ++s->commands;',
     "s.lib.sim_commands(s.handle) == n"),
    ("menu shutter exposes", "host.c",
     'if (s->stock != SHOOT && (!strcmp(cmd, "half") || !strcmp(cmd, "full"))) {', "if (0) {",
     "did not return to shooting"),
    ("live view focus hidden", "draw.c", "if (ui->tile == 6) panel(l, 5, 215, 92, 20, true);",
     "(void)0;", "live view focus not drawn"),
    ("version override", "ui.c", 'if (!strcmp(d->key, "about")) e.value = "Silver Lantern";',
     'if (!strcmp(d->key, "about")) e.value = "Silver Lantern";\n'
     '    if (!strcmp(d->key, "version")) e.value = "R-78 offline UI";',
     "INFO_VERSION[0])' failed"),
]
# Pixel-level faults are judged by the host test, which reads the rendered frame.
PIXEL_FAULTS = ("swapped nibble", "live view focus hidden")


def run(directory, fault=None):
    host = fault and (fault[1] == "host.c" or fault[0] in PIXEL_FAULTS)
    files = [ROOT / name for name in CORE + (["host.c"] if host else [])]
    if fault:
        name, source, before, after, expected = fault
        i = files.index(ROOT / source)
        original = files[i].read_text()
        assert original.count(before) == 1, name
        files[i] = directory / source
        files[i].write_text(original.replace(before, after))
    binary = directory / ("test.so" if host else "test")
    args = (["-shared", "-fPIC", ROOT.parent / "sl_gui_display.c"] if host
            else [ROOT / "test_ui.c"])
    subprocess.run([*CC, *FLAGS, *files, *args, "-o", binary], check=True)
    cmd = [sys.executable, str(ROOT / "test_simulator.py"), "--library", binary] if host else [binary]
    result = subprocess.run(cmd, cwd=directory, capture_output=True, text=True)
    if fault:
        if result.returncode == 0 or expected not in result.stderr:
            raise RuntimeError(f"{name}: unexpected result {result.returncode}\n{result.stderr}")
        print(f"rejected: {name}")
    else:
        result.check_returncode()


if __name__ == "__main__":
    if len(sys.argv) != 2:
        print(f"usage: {sys.argv[0]} LIBRARY_PATH  (e.g. build/libslui.so)", file=sys.stderr)
        sys.exit(2)
    with tempfile.TemporaryDirectory(prefix="sl-ui-controls-") as tmp:
        directory = Path(tmp)
        run(directory)
        subprocess.run([sys.executable, str(ROOT / "test_simulator.py"), "--library",
                        Path(sys.argv[1]).resolve()], check=True)
        for fault in FAULTS:
            run(directory, fault)
    print(f"{len(FAULTS)}/{len(FAULTS)} mutants rejected")
