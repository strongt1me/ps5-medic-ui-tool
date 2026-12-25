<div align="center">

<img src="docs/images/splash.jpg" alt="PS5 Medic: diagnosi del sistema, ripristino, manutenzione" width="860">

# PS5 Medic

**Check-up, diagnosi in linguaggio semplice e riparazione sicura per console PS5 con jailbreak, come app a schermo intero per il televisore con DualSense.**

![Versione](https://img.shields.io/badge/Versione-0.7.1-1f6feb)
![Firmware](https://img.shields.io/badge/FW-da%201.00%20a%2014.22-2ea44f)
![Licenza](https://img.shields.io/badge/Licenza-GPL--3.0--or--later-blue)
![Piattaforma](https://img.shields.io/badge/Piattaforma-PS5%20Payload-003791)
![Lingue](https://img.shields.io/badge/Lingue-DE%20%C2%B7%20EN%20%C2%B7%20FR%20%C2%B7%20IT%20%C2%B7%20ES-lightgrey)

[English](README.md) · [Deutsch](README.de.md) · [Français](README.fr.md) · **Italiano** · [Español](README.es.md)

**[⬇ Scarica: ultima release](https://github.com/strongt1me/ps5-medic-ui-tool/releases/latest)**

<img src="docs/images/it/01_start.png" alt="Schermata iniziale" width="860">

</div>

**PS5 Medic** controlla su una PS5 con jailbreak lo **stato attuale** della configurazione Homebrew (firmware, catena del jailbreak, kstuff, ShadowMount+, payload, giochi, file, configurazione), spiega le cause note degli errori **in linguaggio semplice** e, dove è possibile farlo in modo sicuro, ripara **con backup e funzione di annullamento**. Un solo tasto: *Avvia check-up*.

> **Firmware:** l'app funziona con i firmware da **1.00 a 14.22** (se il jailbreak funziona su quella versione). Finora è stata provata su due console con firmware 12.00: una PS5 Pro con ShadowMount+ 1.7beta12 e una PS5 con Kraken Mount. Gli altri firmware e le altre configurazioni non sono stati provati; per questo le regole sono formulate in base alla versione e contrassegnate singolarmente come *confermate* o *non ancora confermate*.

## Cosa sa fare

<table>
  <tr>
    <td width="50%" valign="top">
      <h3>🩺 Check-up</h3>
      Oltre 100 regole su catena del jailbreak e HEN, ShadowMount+, plugin, memoria, cartelle dei giochi, database, account, Kraken Mount, ampr-emu-ng e cronologia di avvio ed errori. Ogni rilevamento ha gravità, testo chiaro, prova (file/riga/valore), fonte e un'<b>affidabilità con motivazione</b>. Ciò che non si è potuto leggere compare come <i>non controllato</i>, mai come «a posto». Avvisi e note che non puoi risolvere da solo si nascondono con <b>Options</b> (mai quelli critici; riappaiono se la gravità aumenta).
    </td>
    <td width="50%" valign="top">
      <h3>🎮 Per gioco</h3>
      <b>Il gioco non si avvia?</b> La vista «Giochi» riunisce tutto su un titolo: fonti (cartella/immagine), voce nel database di sistema, firmware richiesto e backport, controllo dei file, errori della console, salvataggi, log di ShadowMount+ e possibili cause. Se il <b>backport è integrato nel gioco stesso</b> (la versione SDK dell'<code>eboot.bin</code> non supera il firmware), viene riconosciuto e non segnalato come errore.
    </td>
  </tr>
  <tr>
    <td valign="top">
      <h3>🛠 Riparare con annullamento</h3>
      Venti correzioni reversibili (rinominare l'immagine, impostare la chiave di ShadowMount+, trasferire le righe v1 nelle sezioni v2, togliere BackPork dall'autoload, spostare i duplicati, attesa dell'autoload, voci di autoload doppie o mancanti, attivare l'autoload, mettere da parte un file ELF difettoso o un'immagine vuota, nome file con maiuscole/minuscole errate, resti di trasferimenti interrotti e cartelle di pacchetto incomplete, permesso di esecuzione, righe di ShadowMount+ non valide, Payload Manager nell'autoload, BackPork integrato in autokstuff, file del software di sistema su un'unità USB, contrassegno dell'autotest) e una guida per le immagini annidate. L'anteprima mostra esattamente cosa cambia <b>e cosa viene salvato</b> (copia con dimensione, spostamento senza copia); senza ✕ non succede nulla. Ogni modifica è nel giornale e si può annullare. <b>Mai eliminare</b>, solo spostare o rinominare.
    </td>
    <td valign="top">
      <h3>🧪 Autotest</h3>
      Undici test della console: memoria, temperature, database, payload e immagini, test di lettura, rete locale (solo router), test termico, schemi di memoria, test di scrittura, tasti del controller e schemi di visualizzazione. Ogni test dice cosa <i>non</i> dimostra.
    </td>
  </tr>
  <tr>
    <td valign="top">
      <h3>📚 Codici di errore</h3>
      Opera di consultazione su 152 messaggi come CE-108262-9: spiegazione, passaggi secondo Sony, fonte come testo e codice QR. Dopo un check-up la voce mostra ciò che Medic vede sulla console.
    </td>
    <td valign="top">
      <h3>🕑 Cronologia e confronto</h3>
      Ogni check-up viene salvato separatamente. Il più recente è in alto, quelli precedenti si possono aprire. Il confronto mostra nuovo, risolto (con «con la riparazione: …» se Medic l'ha risolto), gravità cambiata, invariato e la <b>configurazione cambiata</b> (firmware, versione delle regole, versioni di ShadowMount+, kstuff e ampr-emu-ng, numero di giochi).
    </td>
  </tr>
  <tr>
    <td valign="top">
      <h3>📄 Rapporto e aggiornamento delle regole</h3>
      Rapporto Markdown con codice QR per il telefono (indirizzi IP/MAC, ID account e numeri di serie vengono rimossi). Il <b>pacchetto di assistenza</b> (△ nel rapporto) è uno ZIP con rapporti, dati e confronto in cui anche i nomi di giochi e titoli sono sostituiti da segnaposto; la chiave la conservi solo tu. Nuove regole e codici di errore da file o, solo su conferma, da GitHub o da un tuo indirizzo, <b>solo con firma Ed25519 valida</b>.
    </td>
    <td valign="top">
      <h3>🌍 Cinque lingue</h3>
      Deutsch, English, Français, Italiano ed Español (Impostazioni, la scelta viene salvata). Uso con il DualSense.
    </td>
  </tr>
</table>

## Immagini

<table>
  <tr>
    <td width="50%"><img src="docs/images/it/03_findings.png" alt="Rilevamenti"></td>
    <td width="50%"><img src="docs/images/it/04_detail_0.png" alt="Rilevamento nel dettaglio"></td>
  </tr>
  <tr>
    <td width="50%"><img src="docs/images/it/05_fix_preview.png" alt="Anteprima della riparazione con backup"></td>
    <td width="50%"><img src="docs/images/it/06d_compare.png" alt="Confronto di due check-up"></td>
  </tr>
  <tr>
    <td width="50%"><img src="docs/images/it/22_game_detail.png" alt="Vista per gioco"></td>
    <td width="50%"><img src="docs/images/it/17_selftest_list.png" alt="Autotest"></td>
  </tr>
  <tr>
    <td width="50%"><img src="docs/images/it/10_error_codes.png" alt="Codici di errore"></td>
    <td width="50%"><img src="docs/images/it/03b_report.png" alt="Rapporto con codice QR e pacchetto di assistenza"></td>
  </tr>
</table>

## Sicurezza

- **Mai eliminare**, solo spostare o rinominare. Unica eccezione: i check-up salvati dall'app stessa; restano i 50 più recenti e puoi eliminarli nella cronologia. I file che vengono modificati sono prima salvati in backup (`/data/ps5medic/backups/`); ogni modifica è registrata nel journal (`/data/ps5medic/journal.jsonl`).
- **Nessuna scrittura senza ✕**: riparazione e annullamento avvengono solo dopo conferma esplicita nell'anteprima. Altre azioni di scrittura: il rapporto (□), l'aggiornamento delle regole (✕ sulla proposta), la lingua scelta in `/data/ps5medic/config.ini`, i risultati di ogni check-up (`/data/ps5medic/checks/`, per la cronologia e il confronto), il journal e l'unico file di prova dell'autotest approfondito in `/data/ps5medic` (sovrascritto, mai eliminato).
- Le riparazioni scrivono solo in una whitelist (cartelle di ShadowMount+, elenchi di autoload, i propri percorsi di scansione, `/data/ps5medic`). Mai sotto `/system`, `/system_ex`, `/dev` o nella flash. Il riquadro è una cartella in `/data/homebrew/` che copi tu stesso o che crea l'installer `ps5medic-launcher.elf`; il riquadro vero e proprio lo crea ShadowMount+.
- **La rete viene usata solo per il download delle regole**, solo su □ e conferma, solo verso la cartella delle regole di questo progetto su GitHub o verso un tuo indirizzo in `config.ini`, e non viene inviato nulla oltre a un massimo di quattro richieste GET. L'unica eccezione è l'avviso di nuove regole: all'avvio l'app scarica due minuscoli file firmati (`latest.json`, poche centinaia di byte) dallo stesso posto per mostrare «Nuove regole disponibili»; non viene installato né inviato nulla e puoi disattivarlo nelle impostazioni («Segnala nuove regole»). Inoltre nell'autotest c'è un test della rete locale: solo una connessione al router nell'intervallo di indirizzi privato, senza dati, mai verso Internet.
- Nessun exploit, nessuna modifica del firmware, nessuna funzione per procurarsi, sbloccare o distribuire giochi, chiavi o firmware. PS5 Medic ripara l'**ambiente**, non i contenuti. Non consiglia mai un aggiornamento del software di sistema.

## Requisiti

- Una PS5 già con jailbreak, con ELF loader (porta 9021) e FTP (qui porta 2121).
- **ShadowMount+ deve essere in esecuzione**: crea il riquadro e dà all'app accesso a `/data`. Se è fermo, l'app segnala «File del servizio non leggibile».
- L'interfaccia ha due parti: il **riquadro** (un'app nativa che si limita a mostrare e a leggere il DualSense, quindi il tasto PS riporta normalmente alla schermata iniziale della console) e il **servizio** `ps5medicservice.elf`, che legge la console e disegna l'immagine. L'app invia da sé il servizio all'ELF loader (porta 9021) all'avvio; **non servono né websrv né un loader Homebrew**. Senza riquadro funziona solo il payload di diagnosi (`ps5medic.elf`).

## Installazione

1. Copiare le due cartelle della release via FTP in `/data/homebrew/`: `PS5MEDIC` (servizio `ps5medicservice.elf`, payload di diagnosi `ps5medic.elf`, `rules.json`, `error_codes.json`, icona) e `FAKE42007` (l'app nativa).
   In alternativa senza FTP: inviare `ps5medic-launcher.elf` (file separato della release, non nello zip) all'ELF loader (porta 9021) (Payload Manager oppure `nc <ip> 9021 < ps5medic-launcher.elf`). Scrive da sé le due cartelle, non avvia nulla e non cancella nulla; registro: `/data/ps5medic/installer.log`.
2. ShadowMount+ crea in pochi secondi il riquadro **PS5 Medic** sotto «Media».
3. Una pressione sul riquadro avvia l'app (prima la schermata di avvio, poi la schermata iniziale). All'avvio invia il servizio all'ELF loader (porta 9021), che deve essere attivo; un riavvio della console non cambia nulla, il riquadro resta. ◯ nella schermata iniziale chiude app e servizio.

Il riquadro `FAKE42007` sostituisce i metodi precedenti (launcher, websrv, riquadri `FAKE42008` e `FAKE42009`). Se ci sono ancora vecchi riquadri, si possono rimuovere nelle impostazioni di archiviazione della PS5. Dettagli sull'app: [docs/NATIVE.md](docs/en/NATIVE.md).

## Uso

| Schermata | Tasti |
|---|---|
| Avvio | ↑↓ scegliere · ✕ aprire · ◯ uscire |
| Elenco dei rilevamenti | ↑↓ scegliere · L1/R1 pagina · ✕ dettagli · △ riparare/guida · □ rapporto · ◯ indietro |
| Elenco dei rilevamenti (seguito) | Options nascondi · ← confronta con l'ultimo check-up · → rilevamenti nascosti · nel rapporto △ pacchetto di assistenza |
| Dettaglio | ←→ rilevamento precedente/successivo · △ riparare · □ codice di errore · ◯ indietro |
| Anteprima della riparazione | ✕ confermare (scrive) · ◯ annullare |
| Giochi | ↑↓ scegliere · ✕ aprire · L1/R1 altro gioco · ◯ indietro |
| Cronologia, autotest, codici di errore | la barra dei suggerimenti in basso mostra i tasti |

## Payload di diagnosi

`ps5medic.elf` funziona senza interfaccia, **solo in lettura**: scrive `/data/ps5medic/last_check.txt` ed esporta lo stato come snapshot in `/data/ps5medic/snapshots/`. Lo snapshot si può controllare al PC con `medic-cli check` (cartella fixture, vedi sotto).

## Compilare dal codice sorgente

Linux o WSL, CMake, un compilatore C++20. Il nucleo e le regole funzionano anche al PC contro cartelle fixture.

```bash
make test        # test unitari, delle regole, dell'interfaccia e del rapporto su tutte le fixture
make host        # medic-cli e l'anteprima dell'interfaccia su PC
make preview SNAP=tests/fixtures/g1_pos OUT=build/preview PREVIEW_ARGS="--lang fr"   # immagini dell'interfaccia su PC (de en fr it es)
```

Per la console servono il [ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk) **versione 0.52** ([EchoStretch/sdk](https://github.com/EchoStretch/sdk/releases/tag/v0.52)) con il firmware 14.42 e tre correzioni del progetto principale (stato [dfcd88c](https://github.com/ps5-payload-dev/sdk/commit/dfcd88c5b30c6afd60a8ee771e46fef23e6a6aa0)) (`PS5_PAYLOAD_SDK`) e SDL2 per la PS5 (solo per l'interfaccia di riserva); le istruzioni di compilazione si trovano in [docs/PHASE3.md](docs/en/PHASE3.md), struttura e compilazione dell'app nativa in [docs/NATIVE.md](docs/en/NATIVE.md).

```bash
make native-ui                      # app nativa (build-native/FAKE42007)
make ps5-service                    # servizio (ps5medicservice.elf)
make ps5                            # payload di diagnosi (ps5medic.elf)
make deploy-native PS5_HOST=192.168.1.x # app e servizio in /data/homebrew via FTP (l'app deve essere chiusa)
make send-launcher PS5_HOST=192.168.1.x # invia l'installer alla porta 9021: scrive da sé app e servizio in /data/homebrew (senza FTP)
make dist                           # cartella di rilascio e zip in dist/ (solo in locale)
```

Strumenti al PC (`build/medic-cli`):

```bash
medic-cli check   <snapshot-ordner>            # riscontri
medic-cli report  <snapshot-ordner> [--qr]     # rapporto, codice QR facoltativo nel terminale
medic-cli fix     <snapshot-ordner> <regel-id> # vedere il piano (eseguire con --apply --yes, solo su una copia!)
medic-cli history|undo|export ...
```

## Traduzioni

L'interfaccia si trova in `ui/i18n/<lingua>.json`; i testi di conoscenza per francese, italiano e spagnolo sono presenti come integrazione in `knowledge/l10n/` (regole, codici di errore, autotest). Se manca una voce, l'app mostra l'inglese. I rapporti e i testi dinamici dell'anteprima della riparazione (suggerimenti, note, avvisi e messaggi di errore) esistono in tutte e cinque le lingue; lo strumento da riga di comando `medic-cli` sul PC conosce solo tedesco e inglese. `tools/l10n_extract.py` estrae i testi sorgente per i traduttori, `tools/l10n_check.py <lingua>` controlla una traduzione (chiavi, segnaposto, numeri, codici, percorsi).

## Contribuire

**Cercasi tester** (altri firmware e altre configurazioni): [docs/TESTER.md](docs/en/TESTER.md). Segnalare i problemi con il modello di issue, incollando il rapporto (□).

Una nuova regola richiede: una voce in `knowledge/rules.json` con fonte, una fixture positiva e una negativa in `tests/fixtures/` e `expect.json`. I test impongono entrambe. Le fixture sono **sintetiche**: nomi reali di file e giochi non appartengono al repository.

## Documentazione

| File | Contenuto |
|---|---|
| `CLAUDE.md` | Punto di ingresso per Claude Code: obiettivo, stack, limiti, modo di lavorare |
| `docs/en/SPEC.md` | Funzioni, uso, non-obiettivi |
| `docs/en/ARCHITECTURE.md` | Moduli, flusso dei dati, formato delle regole, sicurezza |
| `docs/en/RULES.md` | Catalogo delle regole con fonti, stato e scostamenti |
| `docs/en/DIAGNOSE.md` | Ampliamento della diagnosi: controlli realizzati, decisioni D1–D21, piano di sviluppo |
| `docs/en/ROADMAP.md` | Fasi 0–5 |
| `docs/en/PHASE2.md` fino a `PHASE5.md` | Console e snapshot, interfaccia e contesto app, rapporto e release, aggiornamento delle regole e community |
| `docs/en/TESTER.md` | Partecipare come tester |
| `docs/en/COMMUNITY.md` | Inviare rapporti; come diventano nuove regole e aggiornamenti delle regole |
| `docs/en/NATIVE.md` | L'interfaccia come app nativa: riquadro, servizio, protocollo, stato |
| `knowledge/` | Regole (`rules.json`), codici di errore (`error_codes.json`), traduzioni (`l10n/`) e schemi JSON |

## Licenza e ringraziamenti

PS5 Medic è distribuito sotto la **GNU General Public License, versione 3 o (a scelta) qualsiasi versione successiva** (GPL-3.0-or-later). Il testo della licenza si trova in [LICENSE](LICENSE); ogni file sorgente proprio reca una riga SPDX. Ciò vale anche per il database delle regole `knowledge/rules.json`. Motivo: l'ELF finito si collega alle librerie runtime GPLv3 del ps5-payload-sdk. I componenti di terze parti (MIT, zlib, BSD-2-Clause, DejaVu, stb_image) sono compatibili con la GPL-3.0 e sono elencati con le loro licenze in [THIRD_PARTY.md](THIRD_PARTY.md).

Il repository è **pubblico**; i pacchetti pronti si trovano in [Releases](https://github.com/strongt1me/ps5-medic-ui-tool/releases). Chi distribuisce un pacchetto deve, secondo la GPL, offrire anche il codice sorgente corrispondente.

PS5 Medic è un progetto della community e non è affiliato a Sony. L'uso avviene a proprio rischio.
