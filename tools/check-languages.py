#!/usr/bin/env python3

# NOTE: this file is entirely LLM written. don't trust it 100%

"""Check that every language file defines the same keys as English.ini.

For each device folder under sonix-packer/assets/*/usr/resource/sonix/language:
  - every key in English.ini must exist in every other language file
  - no language file may have keys that English.ini lacks (stale/typo keys)
  - no file may define the same key twice or leave a value empty
  - every placeholder (%s, %d, ...) in a translation must match English
  - a UI key translation must not be the key itself (foo = foo)
Also checks the host mirror (sonix-player/usr/resource/sonix/language) against
R1 when it is present.
Also checks that every UI key used in the C source exists in English.ini and
resolves to a non-empty, non-key value in every language. Extraction covers
direct tr("key"), literals anywhere inside tr(...) expressions, literals
passed to the UI helpers that hand their text to tr() (settingsrow_*,
make_view_choice, menu_row, gui_notify_popup, confirm_notice), key arrays
(label tables) and the known struct key tables.

Exits non-zero if anything is wrong.
"""

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
LANG_DIRS = sorted(ROOT.glob("sonix-packer/assets/*/usr/resource/sonix/language"))
MIRROR_DIR = ROOT / "sonix-player" / "usr" / "resource" / "sonix" / "language"
SRC = ROOT / "sonix-player" / "src"
GUI = SRC / "gui"
REFERENCE = "English.ini"
PLACEHOLDER = re.compile(r"%[-+#0]*\d*(?:\.\d+)?(?:hh|h|ll|l|z)?[diouxXcsfeEgGp%]")

# UI helpers whose literal argument is a translation key (the helper or one of
# its callees passes it through tr()). Indexes are the key argument positions.
# settingsrow_pill_text is absent on purpose: it writes its text as it stands.
UI_KEY_FUNCS = {
    "settingsrow_title": (2,),
    "settingsrow_page": (2,),
    "settingsrow_add": (1,),
    "settingsrow_heading": (1,),
    "settingsrow_action": (1,),
    "settingsrow_slider": (1,),
    "settingsrow_toggle": (1,),
    "settingsrow_toggle_slider": (1,),
    "settingsrow_toggle_pills": (1,),
    "settingsrow_pills": (1,),
    "settingsrow_pill": (1,),
    "settingsrow_toggle_duration": (1,),
    "menu_row": (1,),
    "play_menu_row": (1,),
    "make_view_choice": (1,),
    "gui_notify_popup": (0,),
    "confirm_notice": (0, 1),
}
KEY_LITERAL = re.compile(r"^[a-z][a-z0-9_]*$")
# English words whose tag happens to be the word itself.
IDENTICAL_OK = {"none"}
# Key-like literals in GUI key tables (e.g. PALETTE_NAMES, ORIENT_NAMES).
KEY_ARRAY = re.compile(
    r"const\s+char\s*\*const\s+([A-Za-z_][A-Za-z0-9_]*)\s*(?:\[[^\]]*\])?\s*=\s*\{([^}]*)\}",
    re.S,
)
KEY_ARRAY_NAME = re.compile(
    r"^(?:[A-Z][A-Z0-9_]*_(?:NAMES|KEYS|TAGS|LABELS|TITLES|OPTIONS)|NAMES|button_tag)$"
)
# Key tables outside the GUI that the GUI settings pages read through helpers.
EXTRA_KEY_ARRAYS = {
    ("system/input/keymap.c", "KEYMAP_ACTION_NAMES"),
    ("system/audio/eq.c", "mseb_band_name"),
}
ARRAY_KEY_LITERAL = re.compile(r'"([a-z][a-z0-9]*(?:_[a-z0-9]+)+)"')
SCALAR_KEY = re.compile(
    r'const\s+char\s*\*const\s+[A-Za-z_][A-Za-z0-9_]*\s*=\s*"([a-z][a-z0-9_]*)"'
)
STRUCT_KEY_TABLES = re.compile(
    r"\b(?:SCREEN_OFF|AUTO_OFF|TIMEZONES)\s*\[[^\]]*\]\s*=\s*\{(.*?)\n\};", re.S
)
TILES_LABEL = re.compile(r'\{\s*"[^"]*"\s*,\s*\{\s*"([a-z][a-z0-9_]*)"\s*,')


def parse(path):
    keys, dupes, empties = {}, [], []
    for n, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        s = line.strip()
        if not s or s.startswith((";", "#", "[")) or "=" not in s:
            continue
        key, value = (p.strip() for p in s.split("=", 1))
        if key in keys:
            dupes.append((key, n))
        if not value:
            empties.append((key, n))
        keys[key] = value
    return keys, dupes, empties


def split_args(call):
    args, cur, depth, instr, i = [], [], 0, None, 0
    while i < len(call):
        ch = call[i]
        if instr:
            cur.append(ch)
            if ch == "\\" and i + 1 < len(call):
                cur.append(call[i + 1])
                i += 2
                continue
            if ch == instr:
                instr = None
        elif ch in "\"'":
            instr = ch
            cur.append(ch)
        elif ch in "([":
            depth += 1
            cur.append(ch)
        elif ch in ")]":
            depth -= 1
            cur.append(ch)
        elif ch == "," and depth == 0:
            args.append("".join(cur).strip())
            cur = []
        else:
            cur.append(ch)
        i += 1
    if "".join(cur).strip():
        args.append("".join(cur).strip())
    return args


def call_literal_args(text, func, indexes):
    found = set()
    for m in re.finditer(r"\b" + re.escape(func) + r"\s*\(", text):
        i, depth, instr, start = m.end(), 1, None, m.end()
        while i < len(text) and depth:
            ch = text[i]
            if instr:
                if ch == "\\":
                    i += 1
                elif ch == instr:
                    instr = None
            else:
                if ch in "\"'":
                    instr = ch
                elif ch == "(":
                    depth += 1
                elif ch == ")":
                    depth -= 1
            i += 1
        if depth:
            continue
        args = split_args(text[start : i - 1])
        for idx in indexes:
            if idx < len(args):
                lit = re.fullmatch(r'"([^"]*)"', args[idx])
                if lit and KEY_LITERAL.match(lit.group(1)):
                    found.add(lit.group(1))
    return found


def tr_expression_keys(text):
    # Every key-like literal inside a tr(...) call, including ternaries and
    # string constants expanded by the preprocessor, not just tr("key").
    found = set()
    for m in re.finditer(r"\btr\s*\(", text):
        i, depth, instr, start = m.end(), 1, None, m.end()
        while i < len(text) and depth:
            ch = text[i]
            if instr:
                if ch == "\\":
                    i += 1
                elif ch == instr:
                    instr = None
            else:
                if ch in "\"'":
                    instr = ch
                elif ch == "(":
                    depth += 1
                elif ch == ")":
                    depth -= 1
            i += 1
        if depth:
            continue
        for lit in re.findall(r'"([A-Za-z0-9_]+)"', text[start : i - 1]):
            if KEY_LITERAL.match(lit):
                found.add(lit)
    return found


def indirect_keys(text):
    found = set()
    for func, indexes in UI_KEY_FUNCS.items():
        found |= call_literal_args(text, func, indexes)
    return found


def source_keys(c, text):
    found = tr_expression_keys(text) | indirect_keys(text)
    try:
        rel = c.relative_to(SRC).as_posix()
    except ValueError:
        rel = ""
    in_gui = GUI in c.parents
    for m in KEY_ARRAY.finditer(text):
        name = m.group(1)
        if in_gui and KEY_ARRAY_NAME.match(name):
            found |= set(ARRAY_KEY_LITERAL.findall(m.group(2)))
        elif (rel, name) in EXTRA_KEY_ARRAYS:
            found |= set(ARRAY_KEY_LITERAL.findall(m.group(2)))
    if in_gui:
        for lit in SCALAR_KEY.findall(text):
            if KEY_LITERAL.match(lit):
                found.add(lit)
        for m in STRUCT_KEY_TABLES.finditer(text):
            found |= set(ARRAY_KEY_LITERAL.findall(m.group(1)))
        if rel == "gui/library/music.c":
            for lit in TILES_LABEL.findall(text):
                if KEY_LITERAL.match(lit):
                    found.add(lit)
    return found


def main():
    errors = 0

    def err(msg):
        nonlocal errors
        errors += 1
        print(f"  {msg}")

    if not LANG_DIRS:
        print("no language folders found")
        return 1

    used = set()
    for c in list(SRC.rglob("*.c")) + list(SRC.rglob("*.h")):
        used |= source_keys(c, c.read_text(encoding="utf-8", errors="replace"))

    english_keys = set()
    english_by_device = {}
    for d in LANG_DIRS:
        device = d.parts[-5]
        ref, ref_dupes, ref_empties = parse(d / REFERENCE)
        english_keys |= ref.keys()
        english_by_device[device] = set(ref.keys())
        print(f"[{device}] {len(ref)} keys in {REFERENCE}")
        for k, n in ref_dupes:
            err(f"{REFERENCE}:{n}: duplicate key '{k}'")
        for k, n in ref_empties:
            err(f"{REFERENCE}:{n}: empty value for '{k}'")
        # Runtime harness: every used UI key must resolve in the reference to
        # something other than its own tag.
        for k in sorted(used):
            if k in ref and ref[k] == k and k not in IDENTICAL_OK:
                err(f"{REFERENCE}: value equals key for '{k}'")

        for f in sorted(d.glob("*.ini")):
            if f.name == REFERENCE:
                continue
            keys, dupes, empties = parse(f)
            missing = sorted(ref.keys() - keys.keys())
            extra = sorted(keys.keys() - ref.keys())
            bad_fmt = [k for k in ref.keys() & keys.keys()
                       if sorted(PLACEHOLDER.findall(ref[k])) != sorted(PLACEHOLDER.findall(keys[k]))]
            same_key = sorted(k for k in used if k in keys and keys[k] == k and k not in IDENTICAL_OK)
            if not (missing or extra or dupes or empties or bad_fmt or same_key):
                continue
            print(f" {f.name}:")
            for k in missing:
                err(f"missing: {k}")
            for k in extra:
                err(f"not in English: {k}")
            for k, n in dupes:
                err(f"line {n}: duplicate key '{k}'")
            for k, n in empties:
                err(f"line {n}: empty value for '{k}'")
            for k in sorted(bad_fmt):
                err(f"placeholders differ from English: {k}")
            for k in same_key:
                err(f"value equals key: {k}")

    if len(english_by_device) > 1:
        names = list(english_by_device)
        base = english_by_device[names[0]]
        for other in names[1:]:
            if english_by_device[other] != base:
                for k in sorted(base - english_by_device[other]):
                    err(f"key '{k}' in {names[0]} {REFERENCE} missing in {other}")
                for k in sorted(english_by_device[other] - base):
                    err(f"key '{k}' in {other} {REFERENCE} missing in {names[0]}")

    # Keys used in code that no English file defines.
    undefined = sorted(used - english_keys)
    if undefined:
        print(" source:")
        for k in undefined:
            err(f'key "{k}" has no entry in {REFERENCE}')

    # The host simulator mirror must stay byte-identical to R1 when present.
    r1 = next((d for d in LANG_DIRS if d.parts[-5] == "R1"), None)
    if MIRROR_DIR.is_dir() and r1 is not None:
        expected = sorted(p.name for p in r1.glob("*.ini"))
        actual = sorted(p.name for p in MIRROR_DIR.glob("*.ini"))
        for name in sorted(set(expected) - set(actual)):
            err(f"[host] missing {name}")
        for name in sorted(set(actual) - set(expected)):
            err(f"[host] unexpected {name}")
        for name in sorted(set(expected) & set(actual)):
            if (MIRROR_DIR / name).read_bytes() != (r1 / name).read_bytes():
                err(f"[host] {name} differs from R1")
        print(f"[host] {len(actual)} files mirror R1")

    print(f"runtime UI keys: {len(used)} keys across {len(LANG_DIRS)} devices x "
          f"{len(list(LANG_DIRS[0].glob('*.ini')))} languages")
    print("OK" if not errors else f"{errors} problem(s)")
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
