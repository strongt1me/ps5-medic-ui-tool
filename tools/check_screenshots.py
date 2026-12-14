#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Prueft die Bilder unter docs/images/<sprache>/ nach tools/make_screenshots.sh.

Die Vorschau bricht selbst ab, wenn sie einen Bildschirm nicht erreicht (ui/preview/main.cpp). Dieser Test faengt den Rest: zwei gleiche Bilder
in einer Sprache heissen fast immer, dass zwei Namen denselben Bildschirm zeigen (so zeigten von 0.5.0 bis 0.6.2 fuenf Bilder den Controller-Test),
und jede Sprache muss dieselben Bilder haben. Aufruf: python3 tools/check_screenshots.py   (Exit 1 bei einem Fehler)
"""
import hashlib
import pathlib
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
LANGS = ("de", "en", "fr", "it", "es")


def main():
    errors = []
    names = {}
    for lang in LANGS:
        d = ROOT / "docs" / "images" / lang
        files = sorted(p for p in d.glob("*.png"))
        if not files:
            errors.append(f"{lang}: keine Bilder in {d}")
            continue
        names[lang] = {p.name for p in files}
        seen = {}
        for p in files:
            h = hashlib.sha256(p.read_bytes()).hexdigest()
            if h in seen:
                errors.append(f"{lang}: {p.name} ist dasselbe Bild wie {seen[h]} (zeigen beide denselben Bildschirm?)")
            else:
                seen[h] = p.name
    if names:
        ref = names.get("de") or next(iter(names.values()))
        for lang, n in names.items():
            if n != ref:
                errors.append(f"{lang}: andere Bilder als de (fehlt: {sorted(ref - n)}, zusaetzlich: {sorted(n - ref)})")
    for e in errors:
        print("FEHLER:", e)
    if not errors:
        print(f"Bilder in Ordnung: {len(LANGS)} Sprachen, je {len(ref)} Bilder, keine Doppelten")
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
