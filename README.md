<div align="center">

<img src="docs/images/splash.jpg" alt="PS5 Medic: system diagnosis, recovery, maintenance" width="860">

# PS5 Medic

**Check-up, plain-language diagnosis and safe repair for jailbroken PS5 consoles, as a full-screen app for the TV with DualSense.**

![Version](https://img.shields.io/badge/Version-0.7.1-1f6feb)
![Firmware](https://img.shields.io/badge/FW-1.00%20to%2014.42-2ea44f)
![License](https://img.shields.io/badge/License-GPL--3.0--or--later-blue)
![Platform](https://img.shields.io/badge/Platform-PS5%20Payload-003791)
![Languages](https://img.shields.io/badge/Languages-DE%20%C2%B7%20EN%20%C2%B7%20FR%20%C2%B7%20IT%20%C2%B7%20ES-lightgrey)

**English** · [Deutsch](README.de.md) · [Français](README.fr.md) · [Italiano](README.it.md) · [Español](README.es.md)

**[⬇ Download: latest release](https://github.com/strongt1me/ps5-medic-ui-tool/releases/latest)**

<img src="docs/images/en/01_start.png" alt="Start screen" width="860">

</div>

**PS5 Medic** checks the **live state** of the Homebrew setup on a jailbroken PS5 (firmware, jailbreak chain, kstuff, ShadowMount+, payloads, games, files, configuration), explains known causes of errors **in plain language** and, where it is safe to do so, repairs them **with backup and an undo function**. One button press: *Start check-up*.

> **Firmware:** The app runs on firmwares **1.00 to 14.42** (as far as the jailbreak works there). So far it has been tested on two consoles with firmware 12.00: a PS5 Pro with ShadowMount+ 1.7beta12 and a PS5 with Kraken Mount. Other firmwares and setups have not been tested; the rules are therefore worded per version and each one is marked as *confirmed* or *not yet confirmed*.

## What it can do

<table>
  <tr>
    <td width="50%" valign="top">
      <h3>🩺 Check-up</h3>
      Over 100 rules on the jailbreak chain and HEN, ShadowMount+, plugins, storage, game folders, databases, accounts, Kraken Mount, ampr-emu-ng, and the start-up and error history. Every finding has a severity, plain-language text, evidence (file/line/value), a source and a <b>reliability with a reason</b>. What could not be read is shown as <i>not checked</i>, never as “OK”. Warnings and notices you cannot fix yourself can be hidden with <b>Options</b> (never critical ones; they come back if the severity rises).
    </td>
    <td width="50%" valign="top">
      <h3>🎮 Per game</h3>
      <b>Game won't start?</b> The "Games" view gathers everything about one title: sources (folder/image), entry in the system database, required firmware and backport, file check, console errors, save data, ShadowMount+ log and the possible reasons. If the <b>backport is built into the game itself</b> (the SDK version of the <code>eboot.bin</code> is not higher than the firmware), this is recognised and not reported as an error.
    </td>
  </tr>
  <tr>
    <td valign="top">
      <h3>🛠 Repair with undo</h3>
      Twenty reversible fixes (rename an image, set the ShadowMount+ key, carry v1 lines over into the v2 sections, take BackPork out of autoload, move duplicates, autoload delay, duplicate or missing autoload entries, switch autoload on, set aside a broken ELF file or an empty image, a file name with the wrong case, leftovers of aborted transfers and incomplete pack folders, execute permission, invalid ShadowMount+ lines, the Payload Manager in autoload, autokstuff's own BackPork, the system software file on a USB drive, the self-test marker) and a guide for nested images. The preview shows exactly what changes <b>and what is backed up</b> (copy with size, move without copy); nothing happens without ✕. Every change is in the journal and can be undone. <b>Never delete</b>, only move or rename.
    </td>
    <td valign="top">
      <h3>🧪 Self-test</h3>
      Eleven tests of the console: storage, temperatures, databases, payloads and images, read test, local network (router only), heat test, memory pattern, write test, controller (buttons, sticks, triggers, touchpad, motion) and display patterns. Each test says what it does <i>not</i> prove.
    </td>
  </tr>
  <tr>
    <td valign="top">
      <h3>📚 Error codes</h3>
      Reference for 152 messages such as CE-108262-9: explanation, steps according to Sony, source as text and QR code. After a check-up, the entry shows what Medic sees on the console.
    </td>
    <td valign="top">
      <h3>🕑 History and comparison</h3>
      Every check-up is stored on its own. The newest is at the top, earlier ones can be unfolded. The comparison shows new, resolved (with “by repair: …” when Medic fixed it), severity changed, unchanged and the <b>changed setup</b> (firmware, rules version, ShadowMount+, kstuff and ampr-emu-ng versions, number of games).
    </td>
  </tr>
  <tr>
    <td valign="top">
      <h3>📄 Report and rule update</h3>
      Markdown report with a QR code for your phone (IP/MAC, account IDs and serial numbers are removed). The <b>support package</b> (△ in the report) is a ZIP with reports, facts and comparison in which game and title names are also replaced by placeholders; only you keep the key. New rules and error codes by file or, only on confirmation, from GitHub or your own address, <b>only with a valid Ed25519 signature</b>.
    </td>
    <td valign="top">
      <h3>🌍 Five languages</h3>
      Deutsch, English, Français, Italiano and Español (settings, the choice is saved). Operation with the DualSense.
    </td>
  </tr>
</table>

## Images

<table>
  <tr>
    <td width="50%"><img src="docs/images/en/03_findings.png" alt="Findings"></td>
    <td width="50%"><img src="docs/images/en/04_detail_0.png" alt="Finding in detail"></td>
  </tr>
  <tr>
    <td width="50%"><img src="docs/images/en/05_fix_preview.png" alt="Repair preview with backup"></td>
    <td width="50%"><img src="docs/images/en/06d_compare.png" alt="Comparison of two check-ups"></td>
  </tr>
  <tr>
    <td width="50%"><img src="docs/images/en/22_game_detail.png" alt="Per-game view"></td>
    <td width="50%"><img src="docs/images/en/17_selftest_list.png" alt="Self-test"></td>
  </tr>
  <tr>
    <td width="50%"><img src="docs/images/en/10_error_codes.png" alt="Error codes"></td>
    <td width="50%"><img src="docs/images/en/03b_report.png" alt="Report with QR code and support package"></td>
  </tr>
</table>

## Safety

- **Never deletes**, only moves or renames. The only exception is the app's own saved check-ups: the newest 50 are kept, and you can delete them in the history. Files that are changed are backed up beforehand (`/data/ps5medic/backups/`), and every change is recorded in the journal (`/data/ps5medic/journal.jsonl`).
- **No writing without ✕**: repair and undo happen only after explicit confirmation on the preview. Other write actions: the report (□), the rule update (✕ on the offer), the selected language in `/data/ps5medic/config.ini`, the results of every check-up (`/data/ps5medic/checks/`, for the history and the comparison), the journal and the one test file of the thorough self-test in `/data/ps5medic` (overwritten, never deleted).
- Repairs write only within a whitelist (ShadowMount+ folder, autoload lists, the app's own scan paths, `/data/ps5medic`). Never under `/system`, `/system_ex`, `/dev` or in flash. The tile is a folder under `/data/homebrew/` that you copy yourself or that the installer `ps5medic-launcher.elf` creates; ShadowMount+ creates the tile itself.
- **The network is used only for the rule download**, only on □ and confirmation, only to this project's rule folder on GitHub or to your own address from `config.ini`, and nothing is sent except up to four GET requests. The one exception is a notice about new rules: at startup the app fetches two tiny signed files (`latest.json`, a few hundred bytes) from the same place to show "New rules available"; nothing is installed or sent, and you can turn it off in the settings ("Notify about new rules"). In addition there is a local network test in the self-test: only a connection set-up to the router in the private address range, without data, never to the internet.
- No exploits, no firmware changes, no functions for obtaining, unlocking or distributing games, keys or firmware. PS5 Medic repairs the **environment**, not content. It never recommends a system software update.

## Requirements

- An already jailbroken PS5 with an ELF loader (port 9021) and FTP (port 2121 here).
- **ShadowMount+ must be running**: it creates the tile and gives the app access to `/data`. If it is stopped, the app reports “Service file not readable”.
- The interface has two parts: the **tile** (a native app that only displays and reads the DualSense, so the PS button simply returns to the home screen) and the **service** `ps5medicservice.elf`, which reads the console and draws the picture. The app sends the service to the ELF loader (port 9021) itself on start; **neither websrv nor a Homebrew loader is needed**. Without the tile, only the diagnostic payload (`ps5medic.elf`) runs.

## Installation

1. Copy the two folders from the release to `/data/homebrew/` via FTP: `PS5MEDIC` (service `ps5medicservice.elf`, diagnostic payload `ps5medic.elf`, `rules.json`, `error_codes.json`, icon) and `FAKE42007` (the native app).
   Alternative without FTP: send `ps5medic-launcher.elf` (a separate file in the release, not in the zip) to the ELF loader (port 9021) (Payload Manager or `nc <ip> 9021 < ps5medic-launcher.elf`). It writes both folders itself, starts nothing and deletes nothing; log: `/data/ps5medic/installer.log`.
2. ShadowMount+ creates the **PS5 Medic** tile under "Media" within seconds.
3. Pressing the tile starts the app (first the splash screen, then the start screen). On start it sends the service to the ELF loader (port 9021), which must be running; a restart of the console changes nothing, the tile remains. ◯ on the start screen ends the app and the service.

The `FAKE42007` tile replaces the earlier ways (launcher, websrv, tiles `FAKE42008` and `FAKE42009`). If old tiles are still there, they can be removed in the PS5 storage settings. Details about the app: [docs/en/NATIVE.md](docs/en/NATIVE.md).

## Controls

| Screen | Buttons |
|---|---|
| Start | ↑↓ select · ✕ open · ◯ quit |
| Findings list | ↑↓ select · L1/R1 page · ✕ details · △ repair/guide · □ report · ◯ back |
| Findings list (more) | Options hide · ← compare with the last check-up · → hidden findings · in the report △ support package |
| Detail | ←→ previous/next finding · △ repair · □ error code · ◯ back |
| Repair preview | ✕ confirm (writes) · ◯ cancel |
| Games | ↑↓ select · ✕ open · L1/R1 other game · ◯ back |
| History, self-test, error codes | The hint bar at the bottom shows the buttons |

## Diagnostic payload

`ps5medic.elf` runs without a UI, **read-only**: it writes `/data/ps5medic/last_check.txt` and exports the state as a snapshot to `/data/ps5medic/snapshots/`. The snapshot can be checked on the PC with `medic-cli check` (fixture folder, see below).

## Building from source

Linux or WSL, CMake, a C++20 compiler. The core and the rules also run on the PC against fixture folders.

```bash
make test        # Unit, rule, UI and report tests against all fixtures
make host        # medic-cli and the PC preview of the UI
make preview SNAP=tests/fixtures/g1_pos OUT=build/preview PREVIEW_ARGS="--lang fr"   # UI images on the PC (de en fr it es)
```

For the console you need the [ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk) **version 0.52** ([EchoStretch/sdk](https://github.com/EchoStretch/sdk/releases/tag/v0.52)) plus firmware 14.42 and three fixes from the main project (its state [dfcd88c](https://github.com/ps5-payload-dev/sdk/commit/dfcd88c5b30c6afd60a8ee771e46fef23e6a6aa0)) (`PS5_PAYLOAD_SDK`) and SDL2 for the PS5 (only for the fallback UI); the build instructions for it are in [docs/en/PHASE3.md](docs/en/PHASE3.md), the structure and build of the native app in [docs/en/NATIVE.md](docs/en/NATIVE.md).

```bash
make native-ui                      # native app (build-native/FAKE42007)
make ps5-service                    # service (ps5medicservice.elf)
make ps5                            # diagnostic payload (ps5medic.elf)
make deploy-native PS5_HOST=192.168.1.x # app and service to /data/homebrew via FTP (the app must be fully closed)
make send-launcher PS5_HOST=192.168.1.x # send the installer to port 9021: it writes app and service to /data/homebrew itself (no FTP)
make dist                           # Release folder and zip under dist/ (local only)
```

Tools on the PC (`build/medic-cli`):

```bash
medic-cli check   <snapshot-ordner>            # Findings
medic-cli report  <snapshot-ordner> [--qr]     # Report, optionally QR code in the terminal
medic-cli fix     <snapshot-ordner> <regel-id> # View the plan (run with --apply --yes, on a copy only!)
medic-cli history|undo|export ...
```

## Translations

The interface is in `ui/i18n/<language>.json`; the knowledge texts for French, Italian and Spanish are provided as a supplement in `knowledge/l10n/` (rules, error codes, self-tests). If an entry is missing, the app shows English. Reports and the dynamic texts of the repair preview (hints, notes, warnings and error messages) exist in all five languages; the command-line tool `medic-cli` on the PC knows only German and English. `tools/l10n_extract.py` pulls the source texts for translators, `tools/l10n_check.py <language>` checks a translation (keys, placeholders, numbers, codes, paths).

## Contributing

**Testers wanted** (other firmwares and setups): [docs/en/TESTER.md](docs/en/TESTER.md). Report problems with the issue template, pasting in the report (□).

A new rule needs: an entry in `knowledge/rules.json` with a source, a positive and a negative fixture under `tests/fixtures/` and `expect.json`. The tests enforce both. Fixtures are **synthetic**: real file and game names do not belong in the repo.

## Documentation

The documents are available in English (`docs/en/`) and German (`docs/`); each has a language switch at the top. `CLAUDE.md` stays German.

| File | Content |
|---|---|
| `CLAUDE.md` | Entry point for Claude Code: goal, stack, limits, way of working |
| `docs/en/SPEC.md` | Functions, operation, non-goals |
| `docs/en/ARCHITECTURE.md` | Modules, data flow, rule format, security |
| `docs/en/RULES.md` | Rule catalogue with sources, status and deviations |
| `docs/en/DIAGNOSE.md` | Diagnostic expansion: checks built, decisions D1–D21, build plan |
| `docs/en/ROADMAP.md` | Phases 0–5 |
| `docs/en/PHASE2.md` to `PHASE5.md` | Console and snapshot, interface and app context, report and release, rule update and community |
| `docs/en/TESTER.md` | Taking part as a tester |
| `docs/en/COMMUNITY.md` | Sending reports, and how they become new rules and rule updates |
| `docs/en/NATIVE.md` | The interface as a native app: tile, service, protocol, status |
| `knowledge/` | Rules (`rules.json`), error codes (`error_codes.json`), translations (`l10n/`) and JSON schemas |

## License and acknowledgements

PS5 Medic is licensed under the **GNU General Public License, version 3 or (at your option) any later version** (GPL-3.0-or-later). The license text is in [LICENSE](LICENSE), and every original source file carries an SPDX line. This also applies to the rule database `knowledge/rules.json`. Reason: the finished ELF links against the GPLv3 runtime libraries of the ps5-payload-sdk. The third-party components (MIT, zlib, BSD-2-Clause, DejaVu, stb_image) are compatible with the GPL-3.0 and are listed with their licenses in [THIRD_PARTY.md](THIRD_PARTY.md).

The repository is **public**; ready-made packages are under [Releases](https://github.com/strongt1me/ps5-medic-ui-tool/releases). Anyone who passes on a package must, under the GPL, also offer the matching source code.

PS5 Medic is a community project and is not affiliated with Sony. Use is at your own risk.
