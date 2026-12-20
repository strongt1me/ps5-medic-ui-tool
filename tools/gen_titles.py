#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Erzeugt knowledge/titles.bin aus den Titellisten von andshrew/PlayStation-Titles (MIT).

Aufruf: python tools/gen_titles.py <PS5_Titles.tsv> <PS4_Titles.tsv> [<Commit>]
Quelle: https://github.com/andshrew/PlayStation-Titles (PS5_Titles.tsv, PS4_Titles.tsv; Lizenz MIT, Copyright (c) 2022 andshrew).

Ausgabe: knowledge/titles.bin = "MTL1", Laenge des Textes (4 Byte, little endian), Text mit zlib gepackt.
Der Text hat je Zeile "<Kennung>\\t<Name>", sortiert, eine Zeile je Kennung (PPSA/CUSA + 5 Ziffern), Kopfzeilen mit "#".
Gelesen von libmedic/src/title_catalog.cpp.
Medic nutzt die Liste nur, um Resten ohne Kachel (Zusatzinhalte ohne Spiel, Lizenzen, Update-Reste) einen Namen zu geben.
"""
import csv
import struct
import zlib
import re
import sys
from pathlib import Path

ID_RE = re.compile(r"^((?:PPSA|CUSA)[0-9]{5})_00$")
DROP = ("™", "®", "©")  # die eingebaute Schrift kennt sie nicht (siehe games.cpp)


def clean(name: str) -> str:
    for ch in DROP:
        name = name.replace(ch, "")
    name = " ".join(name.replace("\t", " ").split())
    return name[:120]


def read(path: Path, out: dict) -> None:
    with path.open(encoding="utf-8", newline="") as fh:
        for row in csv.DictReader(fh, delimiter="\t"):
            m = ID_RE.match(row.get("titleId") or "")
            name = clean(row.get("name") or "")
            if m and name and m.group(1) not in out:
                out[m.group(1)] = name


def main() -> int:
    if len(sys.argv) < 3:
        print(__doc__)
        return 2
    names: dict = {}
    read(Path(sys.argv[1]), names)
    read(Path(sys.argv[2]), names)
    commit = sys.argv[3] if len(sys.argv) > 3 else "unbekannt"
    root = Path(__file__).resolve().parent.parent
    target = root / "knowledge" / "titles.bin"
    lines = [
        "# Titelnamen fuer PS5 Medic, erzeugt von tools/gen_titles.py. Nicht von Hand aendern.",
        "# Quelle: https://github.com/andshrew/PlayStation-Titles (PS5_Titles.tsv, PS4_Titles.tsv), Commit " + commit,
        "# Lizenz der Quelle: MIT, Copyright (c) 2022 andshrew (Text in third_party/andshrew-PlayStation-Titles/LICENSE)",
    ]
    lines += [key + "\t" + names[key] for key in sorted(names)]
    text = ("\n".join(lines) + "\n").encode("utf-8")
    target.write_bytes(b"MTL1" + struct.pack("<I", len(text)) + zlib.compress(text, 9))
    print(f"geschrieben: {target} ({len(names)} Titel, {len(text)} Bytes Text, {target.stat().st_size} Bytes gepackt)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
