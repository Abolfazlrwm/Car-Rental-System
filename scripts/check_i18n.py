#!/usr/bin/env python3
"""Fail when a user-facing English string has no Persian translation.

Scans every string literal handed to L(...) in the console sources plus
every label and group heading of the menus in manager_system/Menus.h,
and checks each one against the translation table in
manager_system/I18n.cpp. Run by CI; run it yourself after adding UI text:

    python3 scripts/check_i18n.py

Dynamic arguments such as L(error.c_str()) cannot be checked statically
and are skipped. Exit status: 0 when complete, 1 when keys are missing.
"""

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SOURCES = ["mainApp.cpp", "manager_system/RentalManager.cpp"]
ESCAPES = {"n": "\n", "t": "\t", '"': '"', "\\": "\\", "r": "\r", "'": "'"}


def read_literal(src, pos):
    """Parse one C string literal starting at src[pos] == '"'."""
    assert src[pos] == '"'
    pos += 1
    out = bytearray()
    while True:
        c = src[pos]
        if c == "\\":
            nxt = src[pos + 1]
            if nxt in ESCAPES:
                out += ESCAPES[nxt].encode()
                pos += 2
                continue
            if nxt == "x":
                digits = re.match(r"[0-9a-fA-F]+", src[pos + 2:]).group(0)
                out.append(int(digits, 16) & 0xFF)
                pos += 2 + len(digits)
                continue
            if nxt == "u":
                out += chr(int(src[pos + 2:pos + 6], 16)).encode()
                pos += 6
                continue
            raise ValueError(f"unsupported escape \\{nxt}")
        if c == '"':
            return out.decode("utf-8"), pos + 1
        out += c.encode("utf-8")
        pos += 1


def skip_space(src, pos):
    while pos < len(src) and src[pos] in " \t\r\n":
        pos += 1
    return pos


def read_concatenation(src, pos):
    """Adjacent literals concatenate: "a" "b" -> "ab". None if no literal."""
    pos = skip_space(src, pos)
    if pos >= len(src) or src[pos] != '"':
        return None, pos
    parts = []
    while pos < len(src) and src[pos] == '"':
        value, pos = read_literal(src, pos)
        parts.append(value)
        pos = skip_space(src, pos)
    return "".join(parts), pos


def strip_comments(src):
    """Blank out // and /* */ comments without touching string literals."""
    out = []
    i = 0
    in_string = False
    while i < len(src):
        c = src[i]
        if in_string:
            out.append(c)
            if c == "\\":
                out.append(src[i + 1])
                i += 2
                continue
            if c == '"':
                in_string = False
            i += 1
            continue
        if c == '"':
            in_string = True
            out.append(c)
            i += 1
        elif src.startswith("//", i):
            j = src.find("\n", i)
            i = len(src) if j == -1 else j
        elif src.startswith("/*", i):
            j = src.find("*/", i)
            out.append(" " * (j + 2 - i))
            i = j + 2
        else:
            out.append(c)
            i += 1
    return "".join(out)


def table_keys():
    src = (ROOT / "manager_system/I18n.cpp").read_text(encoding="utf-8")
    body = src[src.index("kTable[] = {"):]
    body = body[:body.index("\n};")]
    keys = set()
    pos = 0
    while True:
        pos = body.find('{"', pos)
        if pos == -1:
            return keys
        key, after = read_concatenation(body, pos + 1)
        keys.add(key)
        pos = after


def used_keys():
    found = {}
    for name in SOURCES:
        src = strip_comments((ROOT / name).read_text(encoding="utf-8"))
        for match in re.finditer(r"\bL\(", src):
            literal, _ = read_concatenation(src, match.end())
            if literal:
                found.setdefault(literal, name)
    menus = strip_comments((ROOT / "manager_system/Menus.h").read_text(encoding="utf-8"))
    for match in re.finditer(r'\{\s*"([^"]+)",\s*\d+,\s*"([^"]+)"\s*\}', menus):
        found.setdefault(match.group(1), "Menus.h (group)")
        found.setdefault(match.group(2), "Menus.h (label)")
    return found


def main():
    keys = table_keys()
    missing = {text: where for text, where in used_keys().items() if text not in keys}
    if not missing:
        print(f"i18n: every checked string has a Persian translation ({len(keys)} table entries)")
        return 0
    print(f"i18n: {len(missing)} string(s) without a Persian translation:")
    for text, where in sorted(missing.items(), key=lambda kv: (kv[1], kv[0])):
        print(f"  {where}: {text!r}")
    return 1


if __name__ == "__main__":
    sys.exit(main())
