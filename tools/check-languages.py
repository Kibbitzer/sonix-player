#!/usr/bin/env python3

# NOTE: this file is entirely LLM written. don't trust it 100%

"""Check that every language file defines the same keys as English.ini.

For each device folder under sonix-packer/assets/*/usr/resource/sonix/language:
  - every key in English.ini must exist in every other language file
  - no language file may have keys that English.ini lacks (stale/typo keys)
  - no file may define the same key twice or leave a value empty
  - every placeholder (%s, %d, ...) in a translation must match English
Also checks that every tr("key") used in the C source exists in English.ini.
Indirect keys are checked too: literals passed to the UI helpers that hand
their text to tr() (settingsrow_*, menu_row, gui_notify_popup, confirm_notice)
and key-like literals in GUI key arrays.

Exits non-zero if anything is wrong.
"""

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
LANG_DIRS = sorted(ROOT.glob("sonix-packer/assets/*/usr/resource/sonix/language"))
SRC = ROOT / "sonix-player" / "src"
REFERENCE = "English.ini"
PLACEHOLDER = re.compile(r"%[-+#0]*\d*(?:\.\d+)?(?:hh|h|ll|l|z)?[diouxXcsfeEgGp%]")

# UI helpers whose literal argument is a translation key (the helper or one of
# its callees passes it through tr()). Indexes are the key argument positions.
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
    "settingsrow_pill_text": (1,),
    "settingsrow_toggle_duration": (1,),
    "menu_row": (1,),
    "play_menu_row": (1,),
    "gui_notify_popup": (0,),
    "confirm_notice": (0, 1),
}
KEY_LITERAL = re.compile(r"^[a-z][a-z0-9_]*$")
# Key-like literals in GUI key arrays (e.g. PALETTE_NAMES, ORIENT_NAMES).
KEY_ARRAY = re.compile(
    r"const\s+char\s*\*const\s+[A-Z][A-Z0-9_]*(?:_NAMES|_KEYS|_TAGS|_LABELS|_TITLES)"
    r"\s*(?:\[[^\]]*\])?\s*=\s*\{([^}]*)\}",
    re.S,
)
ARRAY_KEY_LITERAL = re.compile(r'"([a-z][a-z0-9]*(?:_[a-z0-9]+)+)"')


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


def indirect_keys(text):
    found = set()
    for func, indexes in UI_KEY_FUNCS.items():
        found |= call_literal_args(text, func, indexes)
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

    english_keys = set()
    for d in LANG_DIRS:
        device = d.parts[-5]
        ref, ref_dupes, ref_empties = parse(d / REFERENCE)
        english_keys |= ref.keys()
        print(f"[{device}] {len(ref)} keys in {REFERENCE}")
        for k, n in ref_dupes:
            err(f"{REFERENCE}:{n}: duplicate key '{k}'")
        for k, n in ref_empties:
            err(f"{REFERENCE}:{n}: empty value for '{k}'")

        for f in sorted(d.glob("*.ini")):
            if f.name == REFERENCE:
                continue
            keys, dupes, empties = parse(f)
            missing = sorted(ref.keys() - keys.keys())
            extra = sorted(keys.keys() - ref.keys())
            bad_fmt = [k for k in ref.keys() & keys.keys()
                       if sorted(PLACEHOLDER.findall(ref[k])) != sorted(PLACEHOLDER.findall(keys[k]))]
            if not (missing or extra or dupes or empties or bad_fmt):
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

    # Keys used in code that no English file defines: direct tr("key"),
    # UI helper literal keys, and key-like literals in GUI key arrays.
    used = set()
    for c in list(SRC.rglob("*.c")) + list(SRC.rglob("*.h")):
        text = c.read_text(encoding="utf-8", errors="replace")
        used |= set(re.findall(r'\btr\("([A-Za-z0-9_]+)"\)', text))
        used |= indirect_keys(text)
        if (SRC / "gui") in c.parents:
            for m in KEY_ARRAY.finditer(text):
                used |= set(ARRAY_KEY_LITERAL.findall(m.group(1)))
    undefined = sorted(used - english_keys)
    if undefined:
        print(" source:")
        for k in undefined:
            err(f'key "{k}" has no entry in {REFERENCE}')

    print("OK" if not errors else f"{errors} problem(s)")
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
