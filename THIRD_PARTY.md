# Third-Party

| Komponente | Version | Lizenz | Ort |
|---|---|---|---|
| [nlohmann/json](https://github.com/nlohmann/json) | 3.11.3 | MIT | `third_party/nlohmann/` (Lizenztext: `LICENSE.MIT`) |
| [TweetNaCl](https://tweetnacl.cr.yp.to/) | 20140427 | Public Domain (D. J. Bernstein u. a.) | `third_party/tweetnacl/` (unverändert; Quelle und Prüfsummen in `SOURCE.txt`; nur Ed25519 wird benutzt) |
| [BearSSL](https://bearssl.org/) | 0.6 | MIT, Thomas Pornin | `third_party/bearssl/` (unverändert, ohne `rand/sysrng.c` gebaut; Quelle und Prüfsumme in `SOURCE.txt`; TLS 1.2 für den Regel-Download, `libmedic/src/posix_http.cpp`) |
| [QR Code generator library (C++)](https://www.nayuki.io/page/qr-code-generator-library) | Commit `bcfe1b0` (2026-10-29) | MIT, Project Nayuki | `third_party/qrcodegen/` (unverändert; Lizenztext steht im Kopf beider Dateien, Commit in `COMMIT.txt`) |

Schrift: Die UI enthält vorgerenderte Glyphen aus [DejaVu Sans](https://dejavu-fonts.github.io/) (Bitstream-Vera-Lizenz mit Public-Domain-Anteilen, frei weitergebbar) in `ui/src/font_data.cpp`. Erzeugt mit `tools/gen_font.py` (benötigt nur beim Neuerzeugen Pillow und die TTF-Dateien; beides wird nicht ausgeliefert).

Wissensbasis: [PS5-Jailbreak-Doctor](https://github.com/asomimlrxd/PS5-Jailbreak-Doctor) (MIT, "Copyright (c) 2026 PS5 Jailbreak Doctor contributors", Repository von asomimlrxd). Seine `knowledge_base.json` (Version 2026.10.17.1) wurde gesichtet und diente als Hinweisgeber für die Regeln B16–B19 und die Erweiterung von B14 (Quellen, Fehlermuster, Einordnung); die Regeltexte, Bedingungen und Fixtures sind eigene Arbeit, die Quellen wurden einzeln bei GitHub nachgeprüft (Einzelheiten und was nicht übernommen wurde: `docs/RULES.md`, „Nachtrag: Doctor-Wissensbasis“). Dateien oder Texte des Doctors liegen nicht im Repo. Lizenztext des Doctors (MIT): Die Erlaubnis wird unentgeltlich erteilt, die Software und zugehörige Dokumentation ohne Einschränkung zu nutzen, zu kopieren, zu ändern, zusammenzuführen, zu veröffentlichen, zu verbreiten, unterzulizenzieren und zu verkaufen, unter der Bedingung, dass der Urheberrechtsvermerk und dieser Erlaubnishinweis in allen Kopien oder wesentlichen Teilen enthalten sind; die Software wird ohne jede Gewährleistung bereitgestellt (englischer Originaltext: https://github.com/asomimlrxd/PS5-Jailbreak-Doctor/blob/main/LICENSE.txt).

Nicht im Repo, nur zum Bauen benötigt: [ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk) (GPLv3, John Törnblom) für `make ps5`, seit 0.7.0 die Fassung 0.52 aus dem Fork [EchoStretch/sdk](https://github.com/EchoStretch/sdk/releases/tag/v0.52), nach 0.7.0 dazu Firmware 14.42 und drei Korrekturen aus dem Hauptprojekt (Stand [dfcd88c](https://github.com/ps5-payload-dev/sdk/commit/dfcd88c5b30c6afd60a8ee771e46fef23e6a6aa0)). Der gebaute ELF linkt gegen dessen Laufzeit-Bibliotheken; deshalb steht PS5 Medic selbst unter GPL-3.0-or-later (siehe `LICENSE`). Die oben genannten Komponenten (MIT, zlib, BSD-2-Clause, DejaVu) sind damit vereinbar.

Native App (`title/build_native_ui.sh`): Der Bau nutzt aus einem lokalen Checkout von [ps5-native-app-boilerplate](https://github.com/drakmor/ps5-native-app-boilerplate) (GPL-3.0-or-later, BlackBearReloaded) das Werkzeug `ps5-native-tool`, die kleine C++-Laufzeit (`app_crt.cpp`), das Linkerskript und die Symbolliste; nichts davon liegt im Repo.

Im Release (`FAKE42007/sce_module/libc.prx`, Quelle der Kachel `make native-ui`): der signierte Laufzeit-Shim der nativen App, erzeugt mit [ps5-native-app-boilerplate](https://github.com/drakmor/ps5-native-app-boilerplate) (GPL-3.0-or-later, ursprünglich von BlackBearReloaded; das Repository nennt `libc_builder.cpp` und die Manifeste unter `tooling/native/runtime/` als unabhängig geschrieben und die erzeugte `libc.prx` als frei von Sony-Laufzeitcode). Die Datei liegt nicht im Repo, nur im Release-Zip; den Quelltext dazu bietet das Boilerplate-Repository an (GPL). Der Ordner heißt nach der Titel-ID `FAKE42007`, wie bei anderen Homebrew-Ordner-Apps.

Im Repo (`third_party/libdeflate/`): libdeflate 1.26 (MIT, Eric Biggers, Lizenztext in `COPYING`), unverändert, nur die zlib-Entpackung für x86-64 (`README.PS5MEDIC`); entpackt die PFSC-Blöcke der `.ffpfsc`-Images. `libmedic/src/imgread.c` und `libmedic/include/medic/imgread.h` stammen aus PS5 Cooling & System Center (derselbe Autor, GPL-3.0-or-later).

Im Repo (`third_party/stb/`): `stb_image.h` (Sean Barrett, stb_image 2.30, MIT oder Public Domain, Lizenztext in `third_party/stb/LICENSE`, Stand der Quelle in `UPSTREAM`), nur JPEG und PNG aus dem Speicher; entschlüsselt das Startbild (`ui/src/splash.cpp`). Die Kopie stammt aus dem Quelltext von PS5 Cooling & System Center (tvapp, GPL-3.0-or-later, unverändert).

Im Repo (`ps5/native_tilemap.inc`): die Kachelung des Bildspeichers, aus dem VideoOut-Treiber von [ps5-payload-dev/SDL](https://github.com/ps5-payload-dev/SDL) übernommen (Simple DirectMedia Layer, Copyright 1997-2018 Sam Lantinga, zlib-Lizenz; der Lizenzhinweis steht im Kopf der Datei). Gehört zur nativen App.

Übersetzungen: Die französischen, italienischen und spanischen Texte in `ui/i18n/` und `knowledge/l10n/` sind eigene Übersetzungen der deutschen und englischen Texte dieses Projekts (GPL-3.0-or-later).

Startbild: `ui/assets/splash.jpg` ist ein vom Autor bereitgestelltes Bild für die App. Hintergrund: `ui/assets/background.jpg` ist ein vom Autor selbst erstelltes Bild (Angabe von Marc, 16. Nov. 2026).

Nicht im Repo: [websrv](https://github.com/ps5-payload-dev/websrv) (GPL-3.0-or-later, John Törnblom). Der Ausweichweg `make launch-ui` ruft es auf der Konsole auf; der Eintrag `ps5/homebrew/homebrew.js` ist eine eigene, kleine Datei für Nutzer, die websrv ohnehin haben. Der frühere eigene Starter mit Code aus websrv (`third_party/websrv-hbldr/`) ist seit dem 17. Dez. 2026 entfernt.

Nicht im Repo, nur für `make ps5-ui` benötigt (Build-Schritte: `docs/PHASE3.md`):
- [ps5-payload-dev/SDL](https://github.com/ps5-payload-dev/SDL) (SDL2, zlib-Lizenz) – VideoOut/Pad-Anbindung. Statisch gelinkt (`libSDL2.a`). **Geänderte Version:** `src/video/ps5/SDL_ps5video.c` fordert 32 statt 64 MB Bildspeicher an (eine Zeile, siehe `docs/PHASE3.md`).
- [libsamplerate](https://libsndfile.github.io/libsamplerate/) 0.2.2 (BSD-2-Clause, Erik de Castro Lopo) – Abhängigkeit von SDL2s Audiopfad, auch wenn PS5 Medic selbst kein Audio ausgibt.

Im Repo und im Installer (`knowledge/titles.bin`, auf der Konsole `/data/homebrew/PS5MEDIC/titles.bin`): Titelnamen aus [andshrew/PlayStation-Titles](https://github.com/andshrew/PlayStation-Titles) (MIT, Copyright (c) 2022 andshrew, Lizenztext in `third_party/andshrew-PlayStation-Titles/LICENSE`), nur Kennung und Name, gepackt von `tools/gen_titles.py`; der Commit der Quelle steht in der Kopfzeile der Datei.

## SQLite 3.54.1 (`third_party/sqlite3/`)

Gemeinfrei (Public Domain), unveraendert aus der Amalgamation von sqlite.org (Pruefsumme in `third_party/sqlite3/README.md`). Wird ohne Dateizugriff
uebersetzt und nur genutzt, um die Datenbanken der Systemsoftware im Arbeitsspeicher zu pruefen (`PRAGMA integrity_check` auf einer Kopie).

Der Aufbau dieser Pruefung (SQLite ohne Dateisystem-Teil, Datenbank per `sqlite3_deserialize` aus einer Kopie oeffnen, WAL-Modus der Kopie auf
Rollback-Journal umstellen) folgt der Idee von **PS5 Cleanup 1.0.7** (da_Chris86, https://github.com/xXBneutzerNameXx/PS5-Cleanup,
GPL-3.0-or-later, `db/db_sqlite.c` und `db/db_pruefen.c`). Der Code in `libmedic/src/sqlite_check.cpp` ist eigen geschrieben.

## PS5 DevLoop (nur Vertrag, kein Code)

Der Screenshot-Hook der UI (`ui/src/shot_hook.cpp`) folgt dem Vertrag aus der `AGENTS.md` von [PS5 DevLoop](https://github.com/griches/PS5_DevLoop) (Gary Riches, GPL-3.0-or-later): Anforderungsdatei entfernen, neues Bild in einen eigenen Ordner schreiben. Es wurde kein Code von DevLoop übernommen; Beschreibung und Vorbehalte in `docs/DEVLOOP.md`.
