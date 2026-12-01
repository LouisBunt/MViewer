# Brücke zu Formwerk

Stand: MViewer 2.0.0, geprüft gegen Formwerk 1.2.0 (Quelltext-Stand `b1b1b09`).

Dieses Dokument sagt dir, wie ein Charakter, ein Set oder ein einzelnes Teil aus MViewer in
Formwerk landet, was dabei auf der Platte entsteht und wie die Übergabedatei aufgebaut ist.
Am Ende stehen drei fertige Issue-Texte für Formwerk, mit denen aus dem Ziehen einer Datei
später ein einziger Knopf werden kann.

---

## 1. Kurz gesagt

MViewer und Formwerk reden nicht direkt miteinander. MViewer schreibt einen **Ordner**:
darin die druckfertigen Teile als eine 3MF-Datei und eine kleine Beschreibung,
`uebergabe.json`. Formwerk liest die 3MF-Datei wie jede andere Importdatei.

Das ist Absicht und kein Notbehelf:

- Formwerks Fernsteuerung ist ein Unix-Socket und unter Windows abgeschaltet. MViewer 2.0
  gibt es für Windows und für Linux. Eine direkte Verbindung gäbe es unter Windows also
  nicht; unter Linux benutzt MViewer Formwerks eigenes Werkzeug `formwerk-cli`
  (Abschnitt 5), nie den Socket selbst.
- Formwerk-Plugins dürfen in 1.2.0 keine Dateien annehmen und keine Programme starten.
- Ein Ordner funktioniert überall: von Hand hineinziehen, per Befehlszeile einlesen, oder
  später von Formwerk selbst anfordern lassen. Der Weg kann sich ändern, das Format bleibt.

Die Größe steckt **in der Geometrie**. Formwerk wertet beim Import keine Zusatzangaben aus,
nur Punkte, Einheit und Namen. Deshalb sind die Teile in der 3MF-Datei schon in Millimetern
und in der Größe, die du im Tab „Druck“ eingestellt hast.

---

## 2. So benutzt du die Brücke heute

1. In MViewer den Charakter anziehen, am einfachsten mit einem ganzen Set aus der
   Gegenstandsliste.
2. Tab **„Druck“**: Körpergröße eintragen, Teile ankreuzen, Wandstärke und Druckraum nach
   Wunsch.
3. **„An Formwerk übergeben“** drücken. MViewer exportiert in einen neuen Ordner

   ```
   Dokumente\MViewer\Formwerk-Uebergabe\<Zeitstempel>-<Name>\
   ```

   (unter Linux im Dokumente-Ordner des Desktops, meist `~/Dokumente` oder `~/Documents`)
   und öffnet ihn. Unter Linux ruft MViewer stattdessen zuerst `formwerk-cli` auf, wenn es
   das Werkzeug findet (Abschnitt 5); den Ordner öffnet es dann nur, wenn das nicht klappt.

4. Die Datei **`<Name>.3mf`** aus diesem Ordner ins Formwerk-Fenster ziehen (oder in Formwerk
   `Strg+I`). Im kurzen Import-Dialog stimmen die Vorgaben schon: Einheit „aus der Datei“
   (Millimeter), oben ist Z.

Statt zu ziehen geht auch: **Formwerk mit der Datei starten**, also
`Formwerk <Pfad zur Übergabe>\<Name>.3mf` (Verknüpfung, Skript oder „Öffnen mit“). Das klappt
beim ersten Start und bei schon laufendem Formwerk. Formwerk erkennt, dass die Datei kein
Formwerk-Projekt ist, legt ein **neues Projekt** an (bei ungespeicherter Arbeit fragt es
vorher) und importiert die Teile dort hinein, ohne Import-Dialog, Einheit aus der Datei, oben
Z. In das gerade offene Projekt kommt die Datei auf diesem Weg nicht; dafür bleibt das
Hineinziehen. Gelesen in Formwerks Code (`src/app/startprojekt.ts`) und seinem Test
(`e2e/startprojekt.spec.ts`), mit einer MViewer-Übergabe nicht erprobt.

In Formwerk kommt jedes Teil als eigener Netzkörper an. Enthält die Datei mehrere Teile,
heißen sie so wie in MViewer, zum Beispiel „Schulter links – Item 12345“. Die Namen sind
innerhalb einer Datei eindeutig; nur dann übernimmt Formwerk sie. Liegt in deiner Szene schon
ein Objekt mit demselben Namen (du ziehst dasselbe Set zum zweiten Mal hinein), nummeriert
Formwerk die neuen Teile stattdessen nach dem Dateinamen durch.

**Ein einzelnes Teil heißt in Formwerk wie die Datei**, nicht wie in MViewer: Übergibst du
nur einen Helm als `Probeset.3mf`, liegt in Formwerk ein Körper „Probeset“. Namen aus der
Datei übernimmt Formwerk erst ab zwei Teilen.

Was du in Formwerk danach brauchst, ist alles schon da:

| Du willst | In Formwerk |
|---|---|
| Ein Teil ist größer als der Druckraum | **STL-Zerleger** (Leertaste, „zerleger“): Raster nach Bauraum, Dübellöcher, Mittelebene |
| Formwerk meldet „nicht dicht“ | **Netz reparieren** (in „Geführt“: „STL-Teil reparieren“): verschweißt, schließt Löcher, richtet Flächen aus |
| Ein Teil als echten Körper bearbeiten (Bohrung, Boolesch) | **In Körper umwandeln**: braucht ein dichtes Netz, Vorgabe bis 50 000 Dreiecke, höchstens 200 000 |

Zwei Dinge zum Merken:

- **Die Teile schauen in Formwerk zur Seite.** Ein WoW-Modell blickt entlang +X, Formwerks
  Vorderseite ist −Y. Wer das Teil von vorn sehen will, dreht es um 90° im Uhrzeigersinn um
  die Hochachse (von oben gesehen). Am Maß ändert das nichts.
- **Der Zeitstempel im Ordnernamen ist Weltzeit (UTC)**, damit die Ordner auf jedem Rechner
  gleich sortieren. Er geht im Winter eine Stunde, im Sommer zwei Stunden nach.

Der Übergabe-Ordner gehört dir. Die Deinstallation von MViewer lässt ihn stehen, und MViewer
räumt alte Übergaben nicht von selbst weg.

---

## 3. Was im Ordner liegt

```
20261130-120005-Probeset\
    Probeset.3mf            alle Teile, je Teil ein benanntes Objekt, Millimeter
    Probeset.teile.json     der Teilebericht des Exports (liegt neben jedem Druck-Export)
    uebergabe.json          die Beschreibung der Übergabe (Abschnitt 4)
```

Für Formwerk zählen die 3MF-Datei und `uebergabe.json`. Der Teilebericht ist dieselbe Liste
der Teile ohne die Angaben zu Träger, Set und Herkunft; MViewer schreibt ihn bei jedem
Druck-Export, auch ohne Übergabe.

- Ordner- und Dateinamen werden aus dem Namen des Sets gebildet und dabei entschärft: Es
  bleiben nur Buchstaben, Ziffern, Leerzeichen, `-`, `_` und `.` übrig, höchstens 60 Zeichen.
  Aus `Überwurf (Heroisch)` wird `Überwurf Heroisch`. Ein Name kann so nie aus dem Ordner
  herausführen, kein Windows-Gerätename sein (`CON`, `NUL` …) und nichts enthalten, was eine
  Befehlszeile als Befehl liest.
- **`uebergabe.json` wird zuletzt geschrieben, und zwar in einem Stück.** Solange sie fehlt,
  ist der Ordner nicht fertig. Wer auf eine Übergabe wartet (ein Skript, später Formwerk),
  wartet auf genau diese Datei.
- MViewer schreibt die Übergabedatei nur, wenn jede darin genannte Datei wirklich im Ordner
  liegt und nicht leer ist. Schlägt der Export fehl, gibt es keine Übergabedatei, auch keine
  alte von einem früheren Versuch.

---

## 4. Die Übergabedatei `uebergabe.json`

Format `mviewer-uebergabe`, Version 1. UTF-8 ohne BOM, ein JSON-Objekt. Die Schlüssel stehen
alphabetisch in der Datei; auf die Reihenfolge darf sich kein Leser verlassen.

### Beispiel

Erfundene Namen und Nummern; Zahlenlisten sind hier in eine Zeile gezogen.

```json
{
    "achsen": { "oben": "+Z", "vorne": "+X" },
    "dateien": [
        { "bytes": 2854, "name": "Probeset.3mf" }
    ],
    "einheit": "mm",
    "erzeugt": "2026-11-30T12:00:05Z",
    "format": "mviewer-uebergabe",
    "hinweise": [
        "Schulter rechts: offene Kante, nicht verschlossen."
    ],
    "massstab": { "bezug": "koerpergroesse", "faktor": 61.3, "koerpergroesseMm": 1750 },
    "quelle": { "programm": "MViewer", "spielversion": "12.0.1.65432", "version": "2.0.0" },
    "set": { "id": 4711, "name": "Probeset" },
    "teile": [
        {
            "aufbereitung": { "verfeinert": 0, "verschweisst": true, "wandMm": 2 },
            "datei": "Probeset.3mf",
            "dreiecke": 48210,
            "geschlossen": true,
            "huelleMm": { "max": [-0.5, 90, 160.25], "min": [-210.5, -90, 0] },
            "itemId": 90001,
            "objekt": "Schulter links – Item 90001",
            "schnittVon": null,
            "seite": "links",
            "slot": "schulter",
            "slotNr": 1
        },
        {
            "aufbereitung": { "verfeinert": 0, "verschweisst": true, "wandMm": 2 },
            "datei": "Probeset.3mf",
            "dreiecke": 48198,
            "geschlossen": false,
            "huelleMm": { "max": [210.5, 90, 160.25], "min": [0.5, -90, 0] },
            "itemId": 90001,
            "objekt": "Schulter rechts – Item 90001",
            "schnittVon": null,
            "seite": "rechts",
            "slot": "schulter",
            "slotNr": 1
        }
    ],
    "traeger": { "geschlecht": "w", "rasse": "Mensch" },
    "version": 1
}
```

### Felder

| Feld | Immer da | Bedeutung |
|---|---|---|
| `format` | ja | immer `"mviewer-uebergabe"` |
| `version` | ja | `1`. Steigt nur, wenn ein alter Leser die Datei falsch verstehen würde. Neue Felder erhöhen sie nicht. |
| `erzeugt` | ja | Zeitpunkt des Schreibens, UTC, `JJJJ-MM-TTThh:mm:ssZ` |
| `quelle` | ja | `programm` (`"MViewer"`), `version` des Programms, `spielversion` der Spieldaten |
| `einheit` | ja | immer `"mm"` |
| `achsen` | ja | `oben` und `vorne` als Achse mit Vorzeichen. Heute `+Z` und `+X`. |
| `massstab` | ja | `faktor`: Millimeter je Modelleinheit. `bezug`: `"koerpergroesse"` (auf einen Menschen skaliert, dann steht `koerpergroesseMm` dabei) oder `"frei"` (Figur mit vorgegebener Höhe). |
| `traeger` | nein | `rasse` und `geschlecht` des Charakters, wie MViewer sie anzeigt |
| `set` | nein | `id` und `name` des Sets, wenn eines angelegt wurde. Aus MViewer 2.0 ist `id` immer `0`: Beim Anlegen kommt nur der Name des Sets bei der Übergabe an. Wurden danach einzelne Teile gewechselt, steht trotzdem der Name des zuletzt angelegten Sets da. |
| `modell` | nein | was der Exporter über das Modell berichtet, unverändert weitergereicht |
| `dateien` | ja | jede Datei, die ein Teil nennt, einmal: `name` (ohne Pfad) und `bytes`. Der Teilebericht `<Name>.teile.json` steht nicht darin. |
| `teile` | ja | ein Eintrag je Teil, mindestens einer (siehe unten) |
| `hinweise` | ja | Sätze für den Menschen, auch leer. Hinweise des Exports, dazu was Formwerk mit den Teilen nicht tun wird (Namen nicht eindeutig, Netz zu groß). |

Je Teil:

| Feld | Bedeutung |
|---|---|
| `datei` | Dateiname im selben Ordner, nie ein Pfad; ohne Doppelpunkt und ohne führenden Punkt |
| `objekt` | Name des Objekts in der 3MF-Datei. So heißt das Teil nach dem Import in Formwerk, wenn die Datei mehrere Teile enthält. Ein einzelnes Teil nennt Formwerk nach der Datei (`Probeset.3mf` → „Probeset“). |
| `slot` | ein kleingeschriebenes Wort: der Ausrüstungsplatz (`kopf`, `schulter`, `brust` …) oder, wenn das Teil kein Gegenstand ist, `koerper` (der nackte Körper), `figur` (Charakter samt Ausrüstung als ein Stück), `modell` (ein Modell, das kein Charakter ist); `teil`, wenn sich kein Wort fand |
| `slotNr` | Nummer des Ausrüstungsplatzes in MViewer (`0` Kopf, `1` Schulter …); `-1`, wenn das Teil keinen Platz hat. Zum Sortieren, nicht zum Anzeigen. |
| `seite` | `links`, `rechts` oder `mitte`. Ein Paar, das das Spiel als ein Netz liefert (beide Handschuhe, beide Stiefel), kommt als zwei Teile, `links` und `rechts`. |
| `itemId` | Gegenstandsnummer des Spiels; `0`, wenn das Teil kein Gegenstand ist (Körper) |
| `huelleMm` | umschließender Quader in Millimetern: `min` und `max` je `[x, y, z]` |
| `dreiecke` | Anzahl der Dreiecke |
| `geschlossen` | `true`, wenn das Netz wasserdicht ist: jede Kante gehört zu genau zwei Dreiecken, und sie umschließen ein Volumen. Ein Umhang aus Vorder- und Rückseite hat keine offene Kante und ist trotzdem nicht geschlossen. |
| `schnittVon` | `null`, oder der Name des Teils, aus dem dieses Stück geschnitten wurde |
| `aufbereitung` | was MViewer am Netz getan hat: verschweißt, Wandstärke in mm, Glättungsstufe |

Die Teile stehen in fester Reihenfolge: zuerst der Körper, dann die Ausrüstung nach
`slotNr`, links vor rechts. Dieselbe Ausrüstung ergibt bei jedem Export dieselbe Reihenfolge
und dieselben Dateinamen.

Die Felder je Teil schreibt der Exporter; die Übergabe reicht sie unverändert weiter, auch
solche, die hier noch nicht stehen. Nur `datei` wird immer auf den bloßen Dateinamen gekürzt.

### Regeln für jedes Programm, das die Datei liest

1. **Auf `uebergabe.json` warten.** Vorher ist der Ordner nicht fertig.
2. **`format` und `version` prüfen.** Eine höhere Version ablehnen statt raten.
3. **Unbekannte Felder überspringen.** Fehlt ein Feld, das laut Tabelle nicht immer da ist,
   ist das kein Fehler.
4. **Nichts glauben.** Die Datei kann von jedem Programm stammen. `dateien[].name` und
   `teile[].datei` nur als Namen im selben Ordner verwenden: alles mit `/`, `\`, `:` oder
   einem führenden Punkt ablehnen, die Größe gegen `bytes` prüfen, Texte nur als Text anzeigen.
5. **Die Geometrie ist die Wahrheit.** Größe und Lage stehen in den Punkten. `huelleMm` ist
   zum Nachprüfen der **Größe** da: Weicht nach dem Import die Ausdehnung eines Teils
   (`max − min` je Achse) ab, stimmt die Einheit nicht. Die Lage selbst taugt dafür nicht:
   Formwerk schiebt importierte Teile in der Vorgabe aufs Bett und an den Ablageplatz
   (`aufsBett`, `ablage` in `src/import/optionen.ts`), `min` und `max` sind danach andere
   Zahlen, auch wenn alles stimmt.
6. **Teile über `objekt` zuordnen**, nicht über die Reihenfolge. `objekt` ist der Name des
   Objekts in der Datei. Wer stattdessen Formwerks Szene nach dem Import ansieht, findet den
   Namen dort nur bei Dateien mit mehreren Teilen wieder; steht für eine Datei genau ein Teil
   in `teile`, heißt der Körper wie die Datei und wird über `datei` zugeordnet.

Geprüft ist das mit Formwerks eigenem 3MF-Leser (`src/import/dreimf.ts`, 1.2.0): Eine von
MViewer geschriebene Übergabe mit zwei Teilen kam ohne Warnung an, Einheit Millimeter, beide
Namen gleich `objekt`, beide Hüllen gleich `huelleMm`. Das ist die Datei, wie der Leser sie
sieht, vor dem Verschieben aufs Bett; der ganze Import im laufenden Programm ist nicht
erprobt.

---

## 5. Direkter Weg über `formwerk-cli`

Formwerk bringt unter Linux ein Befehlszeilen-Werkzeug mit, das eine Datei ins laufende
Fenster importiert. MViewer kann es nach dem Export selbst aufrufen:

```
formwerk-cli import <Pfad zur 3MF> --einheit mm --achse z
```

Welches Programm MViewer dafür nimmt:

1. Steht in `userSettings/qt-frontend.ini` eine Zeile `cli=`, gilt sie, auf jedem System:

   ```ini
   [formwerk]
   cli=/home/du/.local/bin/formwerk-cli
   ```

2. Sonst, **nur im Linux-Bau von MViewer**, sucht es `formwerk-cli` selbst: im Suchpfad
   (`PATH`), in `~/.local/bin` (Formwerks Setup „Für mich“) und in
   `/opt/Formwerk/resources/fern`.
3. Unter Windows sucht MViewer nicht. Ohne `cli=` öffnet es nur den Ordner (Abschnitt 2).

Findet MViewer unter Linux kein Werkzeug, läuft Formwerk aber (sein Socket ist da), sagt die
Meldung das und nennt die ini-Zeile.

**Den Pfad mit Schrägstrichen `/` schreiben**, auch einen Windows-Pfad
(`cli=C:/Werkzeuge/formwerk-cli.exe`), oder jeden Rückstrich verdoppeln
(`cli=C:\\Werkzeuge\\formwerk-cli.exe`). Ein einzelner Rückstrich ist in dieser Datei ein
Steuerzeichen: Aus `C:\tools\new` würde `C:`, ein Tabulator, `ools`, ein Zeilenumbruch, `ew`,
und MViewer meldet dann, der Formwerk-Befehl sei nicht gefunden worden.

Wie MViewer das Programm startet:

- Angegeben sein muss der **vollständige Pfad einer vorhandenen Datei**. Ein bloßer Name
  wird nicht gesucht.
- Es wird **ohne Shell** gestartet; der Dateipfad ist genau ein Argument, egal welche
  Zeichen dein Benutzername oder Ordner enthält. Eine `.bat`- oder `.cmd`-Datei bekommt
  keinen Pfad mit Zeichen wie `&`, `%` oder Klammern, weil Windows Stapeldateien immer durch
  `cmd.exe` schickt; MViewer startet sie dann nicht und sagt das.
- MViewer wartet bis zu 20 Sekunden auf das Ende des Imports. Das Warten läuft neben dem
  Fenster her, du kannst also weiterarbeiten; ein zweites „An Formwerk übergeben“ in dieser
  Zeit wird abgewiesen. Das Ergebnis erscheint als Meldung im Reiter „Druck“:

  | Code von `formwerk-cli` | Anzeige |
  |---|---|
  | 0 | Formwerk hat die Datei übernommen. |
  | 1 | Formwerk hat die Datei nicht importiert. (dazu die letzte Zeile des Werkzeugs) |
  | 2 | Formwerk hat den Aufruf nicht verstanden. |
  | 3 | Formwerk läuft nicht und ließ sich nicht starten. |
  | 4 | Formwerk hat nicht rechtzeitig geantwortet. |

- Dauert der Import länger als die Wartezeit, **bricht MViewer ihn nicht ab**. Formwerk
  verwirft einen Import, sobald das Werkzeug die Verbindung verliert; deshalb lässt MViewer
  das Werkzeug weiterlaufen und meldet „Formwerk arbeitet noch an der Datei“. Das gilt
  auch, wenn du MViewer danach schließt: Das Werkzeug hängt nicht an MViewer und läuft zu
  Ende. Endet es, solange MViewer noch läuft, räumt MViewer hinter ihm auf (die temporäre
  Datei `mviewer-formwerk-*.log` mit seinen Meldungen, unter Linux auch den beendeten
  Prozess). Wird MViewer vorher geschlossen, bleibt diese kleine Datei im Temp-Ordner liegen.
- Startet das Werkzeug nicht oder meldet es einen Fehler, öffnet MViewer den Ordner, und
  die Meldung sagt, die Datei ins Formwerk-Fenster zu ziehen.
- MViewer spricht nie selbst mit Formwerks Socket. Das Werkzeug kennt die Protokollversion,
  MViewer nicht.

**Ehrlich dazu:** Dieser Weg ist mit dem echten Formwerk nicht erprobt. Geprüft ist er
im Linux-Bau mit einem nachgebauten `formwerk-cli`: Es bekommt genau die Argumente oben, das
Fenster bleibt während des Wartens bedienbar, Code 0 ergibt „Formwerk hat die Datei
übernommen“, Code 3 die rote Meldung und den geöffneten Ordner.

Läuft MViewer unter Windows (auf einem eigenen Rechner oder unter Wine), gibt es dort kein
`formwerk-cli`: Der Windows-Bau von Formwerk ist nur vorbereitet und liefert das Werkzeug
nicht mit. Unter Wine ginge ein kleines Skript dazwischen, weil MViewer dann einen
Windows-Pfad übergibt und `formwerk-cli` einen Linux-Pfad erwartet:

```sh
#!/bin/sh
# mviewer-nach-formwerk.sh -- MViewer ruft: import <Windows-Pfad> --einheit mm --achse z
befehl="$1"; shift
datei="$(winepath -u "$1")"; shift
exec "$HOME/.local/bin/formwerk-cli" "$befehl" "$datei" "$@"
```

mit `cli=Z:/home/du/bin/mviewer-nach-formwerk.sh` in der ini. Ob Wine ein solches Skript
direkt startet und ob `winepath` darin zur Verfügung steht, ist nicht erprobt. Seit es
MViewer als Linux-Programm gibt, ist dieser Umweg unnötig: Der Linux-Bau übergibt von sich
aus einen Linux-Pfad und findet das Werkzeug selbst.

---

## 6. Übergabe ohne Fenster: `--handover <Ordner>`

Für Skripte, und für den Tag, an dem Formwerk MViewer selbst startet (Vorschlag B unten):

```
MViewer.exe <Modell und Ausrüstung wie bei --export> --handover <Ordner>
```

schreibt die Übergabe **genau in diesen Ordner**, ohne Zeitstempel-Unterordner. Der Ablauf
ist derselbe wie beim Knopf: Eine alte `uebergabe.json` im Ordner wird zuerst entfernt, dann
kommen die Teile, zuletzt die neue `uebergabe.json`. Formwerk wird dabei nicht aufgerufen.
Die Einstellungen kommen aus dem Reiter „Druck“, wie sie gespeichert sind, oder aus
`--body-height` und `--print-mode` auf derselben Befehlszeile. Eine Körpergröße, die keine
Zahl von 80 bis 230 ist (Komma oder Punkt), wird nicht still angepasst: Der Lauf meldet
`--body-height FAILED` und schreibt keine Übergabe.

Ist die Übergabe geschrieben, **beendet sich MViewer** (mit `--shot` erst nach dem Bild),
damit ein Aufrufer auf das Ende des Programms warten kann. Unter Linux endet ein Lauf, der
nichts schreiben konnte, mit Code 1; unter Windows endet er mit 0, und nur das Fehlen von
`uebergabe.json` zeigt den Fehler. Unter Linux darf der Ordner relativ angegeben werden, unter
Windows bitte mit vollem Pfad. Die übrigen Schalter stehen in der `README.md` unter „Running
from the build tree“.

---

## 7. Was heute nicht geht, und warum

| Wunsch | Warum nicht | Was es bräuchte |
|---|---|---|
| Ein Knopf in MViewer, und das Teil steht im **offenen** Formwerk-Projekt (unter Windows) | Formwerks Fernsteuerung ist unter Windows aus. Die Befehlszeile nimmt eine 3MF-Datei zwar an (Abschnitt 2), importiert sie aber immer in ein **neues** Projekt; STL, OBJ und STEP nimmt sie gar nicht. | Vorschlag A |
| MViewer aus Formwerk heraus öffnen | Plugins dürfen keine Programme starten und keine Dateien annehmen. Das kann nur ein Befehl im Kern von Formwerk. | Vorschlag B |
| Ein Formwerk-Plugin liest die Maße und baut etwas dazu (Ständer, Gegenstück) | Plugins sehen in 1.2.0 weder Dateien noch die Szene. | Vorschlag C als Grundlage, dazu die geplante Plugin-Stufe mit Dateidialog |
| Zerlegen mit Dübeln in MViewer | Gibt es in Formwerk schon (STL-Zerleger), und besser. | nichts |

---

## 8. Drei Vorschläge für Formwerk

Keiner davon ist für MViewer 2.0 nötig. Sie machen aus „Datei hineinziehen“ Schritt für
Schritt „ein Knopf“. An den Formwerk-Repositories ist für 2.0 nichts geändert worden; die
Texte unten sind zum Einreichen gedacht.

**So reichst du sie ein:** In `LouisBunt/formwerk` auf „New issue“, Formular **„Wunsch /
Feature request“**. Der Titel beginnt mit `Wunsch: `. Die beiden Textfelder heißen dort wie
die Überschriften unten. Den Haken bei „Mitmachen“ setzt du, wenn du es selbst oder mit
deinem Agenten umsetzen willst.

**Reihenfolge:** A zuerst (klein, kein geschützter Bereich, ein Entwurfs-PR). C jederzeit
(nur Dokumentation). B erst, wenn im Issue geklärt ist, ob Formwerk einen solchen Befehl
haben soll: ein neuer Befehl ist nach `CONTRIBUTING.md` ein größeres Vorhaben und wird erst
besprochen, bevor Code entsteht.

Alle drei halten Formwerks Regeln ein: deutsche Bezeichner und Texte, kein geschützter
Bereich (`src/loeser/`, `drittanbieter/skizzenloeser/`, `native/`, `src/kern2/protokoll.ts`),
keine Änderung am Fern-Protokoll, kein Druckername im Produkttext, Tests in den vorhandenen
Testdateien des Bereichs mit ausgerechneten Sollwerten.

### Vorschlag A

**Titel:** `Wunsch: Datei beim Start ins offene Projekt importieren (formwerk --importieren=<datei>)`

**Was möchtest du tun**

Ich möchte Formwerk von außen eine Netzdatei geben können, die im **offenen Projekt** landet,
so wie beim Ziehen aufs Fenster: Ein anderes Programm oder ein Skript ruft
`formwerk --importieren=teil.3mf` auf, und die Datei wird in das laufende Fenster importiert.
Läuft Formwerk noch nicht, startet es und importiert danach.

Was es schon gibt: `formwerk teil.3mf` nimmt eine fremde 3MF-Datei an, beim ersten Start und
vom zweiten Start (`src/app/startprojekt.ts`, `fremdeImportieren`; getestet in
`e2e/startprojekt.spec.ts`). Sie kommt aber immer in ein **neues** Projekt, nach einer
Nachfrage, wenn etwas ungespeichert ist. Zwei Dinge fehlen:

- **Ins offene Projekt importieren.** Wer an einem Projekt arbeitet und ein Teil dazuholen
  will, bekommt heute ein neues Projekt statt des Teils neben seinen Körpern.
- **Andere Formate.** `electron/startdatei.cjs` sucht in der Befehlszeile nur `.3mf` und
  `.fwplugin`. Für STL, OBJ oder STEP gibt es keinen Weg von außen, außer `formwerk-cli import`
  über die Fernsteuerung, und die ist unter Windows abgeschaltet (`electron/main.cjs`, `FERN`).

Mein Anlass: Ein Exportprogramm schreibt druckfertige Teile als 3MF (wahlweise einzelne STL)
und soll sie mit einem Knopfdruck an Formwerk geben können, auch unter Windows, auch in ein
Projekt, das schon offen ist.

**Wie stellst du es dir vor**

- Neuer Schalter `--importieren=<datei>`, mehrfach erlaubt. Erlaubt sind die Endungen des
  normalen Imports. Nur die Form mit `=`: `startdatei.cjs` überspringt schon heute alles, was
  mit `-` beginnt, der Schalter bleibt also für die Projekt-Erkennung unsichtbar. Bei
  `--importieren teil.3mf` (mit Leerzeichen) fände `projektAusArgv` die Datei zusätzlich und
  holte sie über den heutigen Weg in ein neues Projekt.
- Der heutige Weg (`formwerk teil.3mf` → neues Projekt) bleibt, wie er ist.
- `electron/startdatei.cjs`: eine Funktion `importeAusArgv(argv, o)` neben `projektAusArgv`
  und `pluginsAusArgv`, die die rohen Pfade liefert (gepackt und Entwicklungsstart wie dort,
  `file://` wie dort).
- `electron/main.cjs`: Beim ersten Start merken wie das Startprojekt und nach dem Laden der
  Oberfläche abholen lassen. Beim zweiten Start in `nachVorn`: Fenster nach vorn, jeden Pfad
  mit `pfadPruefen` prüfen (Zweck `import`, Art `lesen`, Arbeitsordner der zweiten Instanz,
  gesperrte Orte wie bei Projekten, Größe wie bei `import-waehlen`), Datei lesen und an die
  Oberfläche schicken. Jeder Versuch steht wie bisher mit `[zweiter Start]` im Protokoll.
- Oberfläche: derselbe Weg wie beim Ziehen aufs Fenster (`src/import/ziehen.ts` ruft
  `dateienImportieren(…, { quelle: "nutzer", dialog: true })`). Der kurze Dialog erscheint
  also wie gewohnt, der Import ist ein Rückgängig-Schritt je Datei, Esc bricht ab. Eine
  abgelehnte Datei gibt eine Meldung mit dem Grund, sonst passiert nichts.
- Ein Projekt und ein Import im selben Aufruf: erst das Projekt öffnen, dann importieren.
- Tests: `scripts/startdatei-test.ts` (argv gepackt und im Entwicklungsstart, mehrere
  Schalter, leerer Wert, unbekannte Endung, Schalter zusammen mit einem Projekt) und
  `scripts/hauptprozess-test.mjs` (zweiter Start mit `--importieren=…` schickt genau eine
  Nachricht an die Oberfläche; ein gesperrter oder fehlender Pfad schickt den Ablehnungstext
  und importiert nichts).
- Nicht Teil davon: Schalter für Einheit und Achse (der Dialog fragt), Ordner beobachten,
  ein eigenes URL-Schema. Kein geschützter Bereich, keine Änderung am Fern-Protokoll.

### Vorschlag B

**Titel:** `Wunsch: Befehl „Aus MViewer holen“ – Teile aus einem anderen Programm als einen Import übernehmen`

**Was möchtest du tun**

Ich stelle in MViewer (meinem Betrachter für WoW-Modelle) eine Rüstung zusammen und will die
druckfertigen Teile in Formwerk weiterbearbeiten: zerlegen, Dübel setzen, etwas anbauen. Heute
exportiere ich in MViewer, suche den Ordner und ziehe die Datei ins Formwerk-Fenster.

Ich möchte das von Formwerk aus anstoßen: Ein Befehl öffnet MViewer, ich wähle dort aus, und
was ich übergebe, liegt danach in Formwerk, mit den richtigen Namen und in der richtigen
Größe.

Das ist ein neuer Befehl und startet ein fremdes Programm. Deshalb möchte ich es erst hier
besprechen, bevor Code entsteht.

**Wie stellst du es dir vor**

- Vorbild ist „Im Slicer öffnen“ (`electron/slicer.cjs` und die `slicer-…`-Aufrufe in
  `electron/main.cjs`), nur in die andere Richtung.
- Das Programm wählt der Nutzer einmal im Dateidialog des Hauptprozesses; der Pfad liegt nur
  dort (eine eigene Datei im Nutzerordner wie `slicer.json`) und wird wie dort geprüft
  (absolut, ausführbar). Die Oberfläche und die Fernsteuerung können so kein beliebiges
  Programm starten lassen. Es wird nie gesucht oder geraten.
- Start ohne Shell (`spawn`), mit genau zwei Argumenten: `--handover <ordner>`. Der Ordner
  ist ein frischer, leerer Ordner im Nutzerordner von Formwerk.
- Formwerk wartet, bis im Ordner die Datei `uebergabe.json` erscheint. Das andere Programm
  schreibt sie zuletzt und in einem Stück; vorher ist die Übergabe nicht fertig. Das Warten
  endet auch, wenn der Nutzer Esc drückt oder das Programm endet, ohne etwas zu übergeben
  (dann eine Meldung, keine Änderung an der Szene).
- Aus `uebergabe.json` wird wenig gelesen und nichts geglaubt: `format` muss
  `mviewer-uebergabe` sein, `version` 1; `dateien[].name` muss ein bloßer Dateiname mit einer
  Import-Endung sein, die Datei muss als normale Datei genau in diesem Ordner liegen
  (`pfadPruefen`) und so groß sein wie angegeben. Alles andere ist Text für die Anzeige.
- Der Import läuft über den vorhandenen Importweg und ist **ein** Rückgängig-Schritt. Die
  Namen kommen aus der Datei (sie sind dort eindeutig; ein einzelnes Teil heißt nach heutiger
  Regel wie die Datei), `hinweise` erscheinen als Warnungen
  des Imports. Mehrere Dateien in einer Übergabe müssten zu einem Schritt zusammengefasst
  werden; das ist die eine Stelle, die über den heutigen Import hinausgeht.
- Der Befehl steht im Register und hat eine Skript-Hilfe mit geprüften Beispielen. Im
  Testmodus startet er nie ein echtes Programm (wie `slicer-oeffnen`).
- Offene Fragen an dich als Maintainer:
  1. Soll der Befehl ein fremdes Programm beim Namen nennen („Aus MViewer holen“) oder
     neutral heißen („Aus Übergabe-Ordner holen“) und jedes Programm annehmen, das
     `--handover <ordner>` versteht?
  2. MViewer 2.0 ist ein Windows-Programm. Unter Linux wäre das gewählte „Programm“ ein
     Startskript, das MViewer unter Wine startet und den Ordner übersetzt. Reicht das, oder
     gehört der Befehl erst in den Windows-Bau?
  3. Darf der Befehl über die Fernsteuerung ausgelöst werden, oder nur von Hand?
- Kein geschützter Bereich. Das Fern-Protokoll bleibt, wie es ist; der Befehl käme nur als
  neuer Eintrag ins Befehlsregister.

### Vorschlag C

**Titel:** `Wunsch: Übergabe-Format für Importe aus anderen Programmen dokumentieren (docs/uebergabe.md)`

**Was möchtest du tun**

Ein anderes Programm (bei mir MViewer) schreibt neben die exportierten Teile eine kleine
Datei `uebergabe.json`: welche Dateien dazugehören, wie die Teile heißen, wie groß sie in
Millimetern sind, woher sie stammen. Ich möchte, dass Formwerk dieses Format als das eigene
Eingangsformat für solche Übergaben beschreibt, damit spätere Arbeit darauf aufbauen kann und
niemand das Format aus fremdem Code erraten muss.

Gebraucht wird es an zwei Stellen: für einen Befehl, der eine Übergabe einliest, und für die
geplante Plugin-Stufe mit Dateidialog. Ein Plugin, das eine Datei über den Dialog bekommt,
könnte aus derselben Beschreibung Maße lesen und etwas Passendes erzeugen. In 1.2.0 können
Plugins keine Dateien annehmen; das Dokument ist die Vorarbeit dafür.

**Wie stellst du es dir vor**

- Eine neue Seite `docs/uebergabe.md`, in eigenen Worten geschrieben, mit einem kleinen
  Beispiel aus erfundenen Namen.
- Inhalt: was ein Leser prüfen muss (`format`, `version`), welche Felder Formwerk auswertet
  (`dateien`, je Teil `datei`, `objekt`, `huelleMm`), welche es nur anzeigt (`hinweise`,
  `set`, `quelle`), und die Regeln: die Datei erscheint zuletzt und in einem Stück, unbekannte
  Felder werden übersprungen, Dateinamen gelten nur im selben Ordner, die Größe steht in der
  Geometrie. `huelleMm` dient zum Nachprüfen der Ausdehnung (`max − min` je Achse), nicht der
  Lage: Der Import schiebt Teile in der Vorgabe aufs Bett und an den Ablageplatz.
- Dazu ein Satz, wie sich das Format ändern darf: neue Felder jederzeit, eine neue `version`
  nur, wenn ein alter Leser die Datei falsch verstehen würde.
- Ein Verweis von `docs/plugins.md` (Abschnitt über das, was Plugins nicht können) auf die
  neue Seite.
- Nur Dokumentation, kein Code. Sobald es einen Leser im Code gibt, sollte das Beispiel der
  Seite von einem Test gelesen werden, damit Seite und Code nicht auseinanderlaufen.

---

## 9. Was geprüft ist und was nicht

| Aussage | Stand |
|---|---|
| Namen werden entschärft, die Übergabedatei kommt zuletzt und nur bei vollständigem Ordner | geprüft: `tests/handovertest` |
| Argumente erreichen das gestartete Programm unverändert und ohne Shell | geprüft unter Linux; unter Windows läuft derselbe Test erst im Windows-Bau |
| Formwerk liest die 3MF-Datei mit Namen, Einheit und Größe wie in `uebergabe.json` | geprüft mit Formwerks 3MF-Leser aus 1.2.0, nicht mit dem laufenden Programm |
| Hineinziehen in das Formwerk-Fenster | nicht erprobt: steht auf der Prüfliste für 2.0 |
| Formwerk mit der 3MF-Datei starten (neues Projekt) | aus Formwerks Code und seinem Test gelesen, mit einer MViewer-Übergabe nicht erprobt |
| Ein noch laufendes `formwerk-cli` überlebt das Schließen von MViewer | geprüft unter Linux: `tests/handovertest` |
| `formwerk-cli` unter Wine, Startskript | nicht erprobt |
| `formwerk-cli` aus dem Linux-Bau von MViewer: Suche, Argumente, Warten ohne Blockieren, Fehlerfall | geprüft mit einem nachgebauten Werkzeug; mit dem echten Formwerk nicht erprobt |
| Formwerk unter Windows | nicht erprobt; der Windows-Bau von Formwerk ist selbst noch nicht erprobt |
