# MViewer 2.0.0

MViewer 2.0 ist für Cosplay und 3D-Druck gemacht: ein ganzes Set mit einem Klick
anziehen, jedes Teil in deiner Körpergröße messen und als druckbare Datei
herausschreiben, auf Wunsch direkt in einen Ordner für Formwerk. Dazu gibt es
MViewer zum ersten Mal auch für Linux, als eine einzelne Datei ohne Wine.

Diese Fassung soll lange halten. Deshalb steckt ein guter Teil der Arbeit in
Dingen, die man nicht sieht: Spieldateien werden geprüft, bevor sie gelesen
werden, Tabellen werden richtig gelesen, und Verbindungen ins Netz gehen nur noch
dorthin, wohin sie sollen.

## Sets wie in der Garderobe

Die Gegenstandssuche beginnt jetzt mit **„Sets“**: den Sets, die das Spiel in der
Garderobe zeigt, mit Klasse, Erweiterung, Schlachtzug oder Saison und einem
Symbol in jeder Zeile.

- **Ein Klick zieht das ganze Set an**, alle Teile auf einmal und in der
  richtigen Farbe.
- Hat ein Set Varianten (Schlachtzugsbrowser, Normal, Heroisch, Mythisch, Elite
  …), erscheinen unter der Zeile kleine Knöpfe dafür.
- Ins Suchfeld darf, was man im Kopf hat: Wörter in beliebiger Reihenfolge
  („zorn krieger“), Namen mit Apostroph („Kel'Thuzad“) oder Umlauten, eine Nummer
  oder ein Wowhead-Link auf ein Item. Ein Item führt zu den Sets, in denen es
  steckt.
- Unter „Einzelteile“ bietet der Rechtsklick auf ein Item „Ganzes Set anlegen“
  für jedes seiner Sets.
- **Strg+F** springt von überall in die Suche. Was angelegt wurde, meldet die
  Statuszeile.
- Ein einzelnes Item wird an der Figur gezeigt, die du zuletzt geladen hast.

Die Symbole kommen aus den Spieldaten; im Online-Modus wird jedes einmal geladen
und dann aufbewahrt. Wer die neue Liste oder die Symbole nicht möchte, schaltet
sie in `userSettings\qt-frontend.ini` unter `[features]` ab
(`transmogSets=false`, `icons=false`).

## Neuer Reiter „Druck“

Ein eigener Reiter (Alt+5) für alles, was aus dem Drucker kommen soll:

- **Tragbar**: Körpergröße einmal eintragen. Die Figur wird so groß gerechnet
  wie du, und alle Teile bekommen denselben Maßstab. Eine Feinanpassung macht
  alle Teile etwas größer, etwa für Polster unter dem Helm.
- **Figur**: die ganze Figur in einem Stück, auf eine Höhe in Millimetern, wie
  der STL-Export bisher.
- Jedes getragene Teil steht in einer Liste mit seiner Größe in Zentimetern und
  einem Schild: **Druckteil** (eigene Form, zum Ankreuzen), **Körperfläche**
  oder **nur Textur**. Daneben steht, ob es in deinen Druckraum passt. Ein Paar
  (Schultern, Handschuhe, Stiefel, Beinschienen) sind zwei Teile, links und
  rechts.
- **Wandstärke** (Vorgabe 2,0 mm): Offene Teile sind hauchdünne Flächen und so
  nicht druckbar; sie bekommen nach innen eine Wand.
- **Glätten** für alte, grobe Modelle und **Auf Druckraum zerteilen** für Teile,
  die größer sind als der Drucker. Die Schnittflächen sind eben und geschlossen,
  wo das Teil selbst geschlossen ist; bei Spielmodellen mit offenen Stellen (oft
  Helme) sagt der Reiter „Druck“, welche Stücke offen bleiben.
- **„Teile exportieren …“** schreibt eine 3MF-Datei mit allen Teilen in
  Millimetern oder je Teil eine STL. Daneben liegt eine Teileliste
  (`<Name>.teile.json`).

Der Abschnitt „3D-Druck“ im Reiter „Export“ führt jetzt dorthin. Der alte
STL-Export der ganzen Figur bleibt, im Reiter „Export“ und auf der Befehlszeile
(`--print-height`, `--export STL,<Datei>`).

Für Maße am besten einen Menschen wählen: Bei anderen Völkern ist die Rüstung
im Spiel oft riesig, und die Teile wachsen mit.

## An Formwerk übergeben

Der Knopf **„An Formwerk übergeben“** schreibt die angekreuzten Teile als eine
3MF-Datei in einen neuen Ordner unter `Dokumente\MViewer\Formwerk-Uebergabe`,
zusammen mit einer kurzen Beschreibung (`uebergabe.json`: Rasse, Geschlecht,
Körpergröße, Spielversion).

- **Unter Windows** öffnet MViewer den Ordner, und du ziehst die 3MF-Datei ins
  Formwerk-Fenster.
- **Unter Linux** sucht MViewer Formwerks Befehl `formwerk-cli` und lässt ihn die
  Datei ins laufende Formwerk laden; das Fenster bleibt dabei bedienbar. Klappt
  das nicht, öffnet sich der Ordner.

Die Übergabe ist mit einem echten Formwerk noch nicht erprobt. Wie der Ordner
aufgebaut ist, steht in `FORMWERK-BRUECKE.md` im Quellcode.

## NPCs in ihrer Ausrüstung

Viele NPCs baut das Spiel aus einem Charaktermodell, etwa Thrall, Tyrande oder
die Stadtwachen. Bisher standen sie im NPC-Browser in Unterwäsche da. Jetzt
tragen sie ihre Rüstung und Waffen, ihre Frisur und ihr Gesicht wie im Spiel.
Ihre Teile stehen im Reiter „Anpassen“ und im Reiter „Druck“ und lassen sich
einzeln ablegen und wieder anlegen. Dafür baut MViewer die Datenbank beim ersten
Start einmal neu auf.

## NPC-Aussehen

Hautfarben, Augen und Augenformen, die es im Spiel nur bei NPCs gibt, stehen
nicht mehr in den Listen des Reiters „Anpassen“. Der neue Schalter
**„NPC-Aussehen anbieten“** (unter „Dämonenjäger“, anfangs aus) holt sie zurück.
Schaltest du ihn wieder aus, bekommt jede Option mit einem solchen Aussehen ihre
erste normale Wahl zurück.

## MViewer für Linux

Neben dem Windows-Setup gibt es als zweiten Download
**`MViewer-2.0.0-x86_64.AppImage`**: eine Datei, die nicht installiert wird.
Herunterladen, ausführbar machen, starten. Qt, OpenSSL und das FBX SDK sind
darin; nötig sind ein 64-Bit-Linux mit glibc 2.35 oder neuer (Ubuntu 22.04,
Arch, CachyOS …), OpenGL und X11 oder XWayland.

Einstellungen, Looks und Caches liegen dort unter `~/.local/share/MViewer` und
`~/.cache/MViewer`. Mehr in `LIESMICH-LINUX.txt` im Paket.

Gestartet ist das Paket unter Ubuntu 22.04, Ubuntu 24.04 und Arch Linux, mit
Software-OpenGL auf einem virtuellen Bildschirm; auf einem echten Desktop mit
Grafikkarte und unter CachyOS selbst noch nicht.

## Behoben

- Welche Wahl eine Rasse in den Anpassungen angeboten bekommt, wurde aus einer
  nur halb gelesenen Tabellenspalte bestimmt. Die Listen können deshalb etwas
  anders aussehen als in 1.5.
- Eine Anpassungsliste zeigt immer die Wahl, die die Figur gerade trägt, auch
  nach einem Import.
- Einzelne Namen von Reittieren und NPCs waren leer oder trugen ein Stück eines
  fremden Namens.
- Nach einem Import, der für ein Item eine Farbvariante nennt, die es nicht hat,
  konnte das Item wie das vorher getragene aussehen.
- Waffen in der linken Hand, die das Spiel gespiegelt zeigt, sind jetzt auch im
  STL-Export gespiegelt. Eine solche STL unterscheidet sich deshalb von der aus
  1.5.

## Sicherheit

- Beschädigte oder manipulierte Modelle, Texturen und Archivdateien werden
  abgelehnt, statt über ihr Ende hinaus gelesen zu werden.
- Wowhead wird nur noch über HTTPS und nur unter wowhead.com abgefragt; alte
  http-Links werden umgeschrieben. Seiten über 5 MB werden nicht gelesen.
- Der Armory-Vermittler muss eine https-Adresse haben, und sein
  Zugangsschlüssel steht nicht mehr im Protokoll.
- Unter Windows liest OpenSSL seine Einstellungen aus einer leeren Datei neben
  dem Programm statt aus `C:\ssl`, das jedes Konto anlegen könnte.
- „Leeren“ im Cache-Dialog löscht nur noch die Dateien, die MViewer selbst
  angelegt hat.

## Was noch nicht drin ist

- Die Größenangaben im Reiter „Druck“ sind am Programm nachgemessen, aber noch an
  keinem echten Druck.
- Zapfen, Passstifte und Schwalbenschwanz-Verbindungen für zerteilte Teile setzt
  MViewer nicht; das können der Slicer und Formwerk.
- Unter Windows gibt es für Formwerk nur das Hineinziehen.
- Werden nach einem Set einzelne Teile gewechselt, tragen Export und Übergabe
  weiter den Namen des Sets.
- Die Set-Liste braucht Spieldaten ab Version 12.0; mit älteren zeigt „Sets“ die
  alte Liste der Item-Sets.
- Bei manchen neuen Sets (etwa „Plattenrüstung des toxischen Gladiators“) stehen
  im Fenster große halb durchsichtige Effektflächen um Kopf und Schultern; das
  war in 1.5 schon so. Im Druck-Export fehlen sie, die Größen gelten ohne sie.

## Installation

`MViewer-Setup-2.0.0.exe` installiert über eine vorhandene 1.5.x, 1.1.x oder
1.0.x hinweg, in deren Ordner; Looks, Einstellungen und Vorschaubilder bleiben
erhalten. Wie zuvor pro Benutzer und ohne Adminrechte.

Beim ersten Start baut MViewer die Datenbank einmal neu auf; das dauert so lange
wie beim allerersten Start.

Der Übergabe-Ordner für Formwerk liegt unter „Dokumente“ und gehört dir: Die
Deinstallation lässt ihn stehen.

Voraussetzungen: Windows 10/11 (64 Bit), OpenGL und entweder eine
WoW-Retail-Installation oder eine Internetverbindung für den Online-Modus. Für
Linux siehe oben.

## SmartScreen

Das Setup ist nicht signiert. Windows zeigt deshalb beim ersten Start
„Der Computer wurde durch Windows geschützt“ — über *Weitere Informationen →
Trotzdem ausführen* geht es weiter. Der SHA-256 der Setup-Datei steht unten,
falls du ihn prüfen willst.
