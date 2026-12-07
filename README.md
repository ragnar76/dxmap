# DxMap

*English version: [docs/README.en.md](docs/README.en.md)*

**Treemap der Plattenbelegung für Atari ST/STE/TT/Falcon, Milan, Hades und FireBee**

DxMap zeigt, wo auf einem Laufwerk oder in einem Ordner der Platz bleibt. Jede Datei
ist ein Rechteck, dessen Fläche ihrer Größe entspricht; Ordner sind verschachtelte
Rechtecke. Große Brocken fallen so auf einen Blick auf. Das Prinzip kennt man von
WinDirStat, GdMap oder KDirStat – DxMap bringt es als GEM-Programm auf den Atari.

Der Name kommt von `Dxreaddir()`, dem MiNT-Aufruf, mit dem DxMap Verzeichnisse liest,
und *Map*.

> **Status: Vorabversion 0.5.0 zum Testen.** Getestet unter ARAnyM mit XaAES,
> MagiC-on-Linux und Hatari (TOS 1.04 und Falcon mit TOS 4.04). Neu in 0.5.0: zweizeilige
> Statusleiste mit dem Eintrag unter der Maus, Legende und Suche nach doppelten Dateien
> (bisher nur in Hatari getestet). Echte Hardware fehlt noch (siehe [`docs/todo.md`](docs/todo.md)). Rückmeldungen sind willkommen.

## Funktionen

- Treemap im Fenster, größenveränderbar, mit eigener Menüzeile
- Farben nach Dateityp (Programme, Archive, Bilder, Musik, Texte, Quelltexte …), die
  Farbe jedes Typs frei wählbar; alternativ Färben nach Alter der Dateien
- Filter: nur einen Dateityp farbig zeigen, alles andere hell
- Freier Speicher des Laufwerks als eigene, schraffierte Kachel
- Kissen-Schattierung ab 256 Farben, flache Farben bei 16 Farben, Muster in
  Monochrom und 4 Farben
- Lange Dateinamen unter MiNT und MagiC
- Zoom in Ordner hinein und wieder heraus, Pfadleiste zum Anklicken, Zoom-Verlauf
  (Zurück/Vor), Auswahl mit den Pfeiltasten
- Rahmen um den Ordner der gewählten Datei
- Fenster *Größte Dateien* (die 50 größten der aktuellen Ansicht) und *Baumansicht*
  (Ordnerbaum mit Größen und Prozentanteilen), beide mit der Treemap gekoppelt
- Legende der Dateitypen (bzw. Altersstufen) mit Anzahl, Größe und Anteil; ein Klick filtert
- Doppelte Dateien finden (gleiche Größe, CRC32, Byte-für-Byte-Vergleich), nach
  verschwendetem Platz sortiert
- Kopieren, Verschieben und Löschen von Dateien und ganzen Ordnern per Rechtsklick
- Einzelnen Ordner neu einlesen statt alles neu zu scannen
- Ausschlussliste für Ordner, die nie gescannt werden (z. B. `U:\PROC` unter MiNT)
- Suche nach Dateinamen mit Markierung der Treffer in der Treemap
- Export der aktuellen Ansicht als Liste (Textdatei, Semikolon-getrennt)
- Zweizeilige Statusleiste mit Ordner, Pfad und Größe der Datei unter der Maus
- Ikonifizieren (AES 4.1) mit kleinem Treemap-Symbol
- Richtige Größen auch für Dateien ab 4 GB (MiNT mit ext2 oder hostfs, über `Fstat64`)
- Einstellungsfenster, Einstellungen dauerhaft in `DXMAP.INF`
- Zeitmessung der einzelnen Phasen (Scan, Sortieren, Layout, Zeichnen)
- Zusammenarbeit mit dem Desktop (AV-Protokoll): Datei öffnen, im Desktop zeigen,
  über den Desktop löschen; Ordner per `VA_START` oder Drag & Drop übergeben
- Fortschritt und Abbruch beim Kopieren, Fensterposition wird gemerkt
- Oberfläche auf Deutsch oder Englisch

## Systemvoraussetzungen

| | |
|---|---|
| Betriebssystem | TOS, EmuTOS, MiNT/FreeMiNT, MagiC |
| AES | jedes GEM-AES; mit Multitasking-AES (XaAES, MagiC, N.AES) im Fenster neben anderen Programmen |
| CPU | 68000 aufwärts, eigene Fassungen für 68020–68060 und für ColdFire (FireBee) – siehe *Herunterladen* |
| Farben | ab 2 Farben; Kissen-Schattierung ab 256 Farben |
| Speicher | pro Datei etwa 32 Byte plus Namenslänge; ein Scan mit 60 000 Dateien braucht grob 3 MB |

## Wie es funktioniert

**Scannen.** DxMap liest den gewählten Ordner mit allen Unterordnern ein:

- unter MiNT und MagiC mit `Dopendir()`/`Dxreaddir()`, das Name und Dateiattribute in
  einem Aufruf liefert (fehlt `Dxreaddir()`, mit `Dreaddir()` + `Fxattr()`); lange
  Namen werden unterstützt, symbolische Links und Gerätedateien übersprungen,
- unter reinem TOS mit `Fsfirst()`/`Fsnext()` und 8.3-Namen.

Der Scan läuft in Zeitscheiben von 50 ms. Dazwischen bleibt das Programm bedienbar,
und **Esc** bricht ab. Knoten und Namen liegen in einem Block-Allokator, also in
32-KB-Blöcken statt einzelner `malloc()`-Aufrufe.

**Layout.** Die Rechtecke werden nach dem *Squarified-Treemap*-Verfahren aufgeteilt,
das möglichst quadratische Kacheln erzeugt. Flächen mit einer Kante unter der
*Mindestgröße* (Voreinstellung 2 Pixel) werden nicht weiter zerlegt, sondern als eine
graue Kachel gezeichnet. Das spart bei großen Bäumen viel Rechenzeit; diese Flächen
wären ohnehin nur Pixelkrümel. Wer jede Datei einzeln sehen will, stellt die
Mindestgröße auf 1.

**Zeichnen.** Alles läuft über das VDI. Beim Vergrößern des Fensters wird erst neu
berechnet, wenn die Größe 300 ms lang unverändert war; bis dahin zeigt die Busy Bee,
dass gearbeitet wird.

## Bedienung

### Start

DxMap öffnet ein Fenster und fragt per Dateiauswahl nach dem Laufwerk oder Ordner.
Alternativ kann ein Pfad als Argument übergeben werden, z. B. `DXMAP.PRG C:\GAMES`,
oder ein Ordner wird auf das Programm-Icon gezogen. Läuft DxMap schon, nimmt es Ordner
auch per `VA_START` (Ziehen auf das Icon) und per Drag & Drop auf sein Fenster
(MiNT/MagiC) entgegen; bei einer Datei wird ihr Ordner gescannt.

### Maus

| Aktion | Wirkung |
|---|---|
| Linksklick auf Kachel | Datei bzw. Ordner wählen; Pfad und Größe erscheinen in der Statusleiste, der Ordner der Datei wird gestrichelt umrandet |
| Doppelklick | eine Ebene tiefer zoomen, in den Ordner, der die Kachel enthält |
| Shift+Doppelklick auf Datei | Datei über den Desktop öffnen (AV-Protokoll) |
| Rechtsklick auf Datei | Popup *Öffnen / Im Desktop zeigen / Kopieren… / Verschieben… / Löschen / Über Desktop löschen / Ordner neu einlesen / Ordner NAME …*; der letzte Eintrag öffnet das Ordner-Popup für den Ordner der Datei |
| Rechtsklick auf graue Ordnerkachel, Ordnerrahmen oder Ordner in der Pfadleiste | Ordner-Popup *Ordner neu einlesen / Hineinzoomen / Im Desktop öffnen / Kopieren… / Verschieben… / Löschen / Über Desktop löschen* (die Dateioperationen nicht für den gescannten Ordner selbst) |
| Klick in die Pfadleiste | direkt in diesen Ordner springen |

Beim Kopieren und Verschieben wird das Ziel über aufklappende Popups gewählt:
Laufwerk → Ordner → Unterordner … mit *„hierher“*, *„.. Zurück“*, Blättern bei langen
Listen, *„Zuletzt“* für das letzte Ziel und *„Dateiauswahl…“* für die normale
Dateiauswahl. Vor dem Überschreiben und vor dem Löschen wird nachgefragt. Die Treemap
wird danach ohne neuen Scan angepasst. Während des Kopierens zeigt die Statusleiste den
Fortschritt in Prozent; **Esc** bricht ab, die angefangene Zieldatei wird gelöscht.

**Ordner** werden samt Inhalt kopiert, verschoben oder gelöscht. Gibt es den Zielordner
schon, fragt DxMap, ob zusammengeführt werden soll; gleichnamige Dateien werden dann
überschrieben. Verschieben auf demselben Laufwerk benennt nur um, sonst wird kopiert und
danach die Quelle gelöscht. Vor dem Löschen zeigt die Rückfrage Größe sowie Zahl der
Dateien und Ordner. Die Statusleiste zählt die erledigten Dateien, **Esc** bricht ab.
Danach liest DxMap nur die betroffenen Ordner neu ein.

### Zusammenarbeit mit dem Desktop

Läuft ein AV-Server (Thing, Jinnee, Gemini, TeraDesk, der MagiC-Desktop …), meldet sich
DxMap dort an. Was der Server kann, erscheint im Rechtsklick-Popup:

- **Öffnen** – die Datei mit dem zugeordneten Programm öffnen (`AV_STARTPROG`),
  auch per Shift+Doppelklick
- **Im Desktop zeigen** – ein Desktop-Fenster auf den Ordner öffnen, die Datei ist
  markiert (`AV_XWIND`); für Ordner *Im Desktop öffnen*
- **Über Desktop löschen** – der Desktop löscht die Datei bzw. den Ordner (`AV_DELFILE`); ob sie dabei
  im Papierkorb landet, hängt von dessen Einstellungen ab

Ohne AV-Server fehlen diese Einträge einfach.

### Tasten

| Taste | Wirkung |
|---|---|
| **Strg+O** / **O** | Ordner öffnen (neuer Scan) |
| **Strg+R** / **R** | aktualisieren (denselben Ordner neu scannen) |
| **Strg+E** | Einstellungen |
| **Strg+F** | Suchen |
| **N** | zum nächsten Suchtreffer |
| **Strg+L** | Liste exportieren |
| **Esc** | laufenden Scan abbrechen (Ergebnis wird als unvollständig markiert) |
| **Return** | eine Ebene tiefer zoomen (wie Doppelklick) |
| **Backspace** | eine Ebene heraus |
| **Undo** / **Shift+Undo** | zurück / vor im Zoom-Verlauf |
| **Clr/Home** | ganz nach oben (gescannter Ordner) |
| **Pfeiltasten** | Auswahl zur benachbarten Kachel bewegen |
| **Strg+G** | Fenster *Größte Dateien* |
| **Strg+B** | Fenster *Baumansicht* |
| **Strg+D** | doppelte Dateien suchen |
| **Strg+C** / **C** | Kissen-Schattierung ein/aus |
| **G** | Ordnerränder ein/aus |
| **A** | nach Alter färben ein/aus |
| **L** | Legende ein/aus |
| **F** | Filter: Popup mit den Dateitypen an der Mausposition |
| **+** / **−** | Mindestgröße der Kacheln erhöhen/verringern |
| **T** | Zeitmessung in der Statusleiste ein/aus |
| **D** | Fenster mit der Aufschlüsselung der Scan-Zeit (genauer, wenn **T** vor dem Scan an war) |
| **Strg+I** / **H** / **?** | Info-Fenster (Version, Copyright, Kurzhilfe) |
| **Strg+Q** / **Q** | beenden |

### Menü

- **DxMap → Info…** (^I)
- **Datei → Öffnen…** (^O), **Suchen…** (^F), **Liste exportieren…** (^L),
  **Einstellungen…** (^E), **Beenden** (^Q)
- **Ansicht → Farbmodus** (^C, Kissen-Schattierung mit Häkchen), **Nach Alter färben** (A),
  **Freien Speicher zeigen**, **Filter…** (F), **Farben…**, **Aktualisieren** (^R),
  **Hineinzoomen**, **Eine Ebene hoch**, **Zurück**, **Vor**, **Ganz nach oben**,
  **Größte Dateien** (^G), **Baumansicht** (^B), **Legende** (L),
  **Doppelte Dateien…** (^D)

Info, Einstellungen und Scan-Details öffnen sich in eigenen Fenstern statt in
Alert-Boxen. Unter MiNT und MagiC laufen andere Programme dabei weiter.

### Größte Dateien und Baumansicht

**Größte Dateien** listet die 50 größten Dateien der aktuellen Ansicht mit Pfad und
Größe. Ein Klick wählt die Datei in der Treemap, ein Doppelklick zoomt in ihren Ordner.

**Baumansicht** zeigt den gescannten Ordner als Baum mit Größe und Anteil am
übergeordneten Ordner. Ein Klick auf **+**/**−** (oder ein Doppelklick) klappt einen
Ordner auf und zu, ein Klick auf einen Ordner zoomt die Treemap dorthin, ein Klick auf
eine Datei zoomt in ihren Ordner und wählt sie. Umgekehrt folgt der Baum der Auswahl in
der Treemap. Beide Fenster lassen sich scrollen, in der Größe ändern und bleiben neben
dem Hauptfenster offen; die Tastenkürzel funktionieren auch dort.

### Legende

**Ansicht → Legende** (L) öffnet ein kleines eigenes Fenster, das Hauptfenster behält
seine Größe. Es listet die Dateitypen der aktuellen Ansicht, nach Größe sortiert, jeweils
mit Farbfeld (so gezeichnet wie die Kacheln, monochrom mit dem Muster), Anzahl der
Dateien, Größe und Anteil; darunter die Summe. Typen, die in der Ansicht nicht vorkommen,
fehlen, und das Fenster passt seine Höhe an. Ist *Nach Alter färben* an, zeigt die
Legende die Altersstufen (bis 1 Woche … älter, ohne Datum).

Ein Klick auf einen Typ setzt den Filter darauf (die Zeile wird invers), ein zweiter
Klick auf dieselbe Zeile oder ein Klick auf die Summe hebt ihn auf. Die Zahlen folgen
Zoom, Neueinlesen und Dateioperationen. Auf schmalen Bildschirmen (unter 60 Zeichen)
fällt die Spalte mit der Anzahl weg. Ob die Legende offen ist und wo sie steht, merkt
sich DxMap in `DXMAP.INF` (Zeile `legend=offen,x,y`).

### Doppelte Dateien

**Ansicht → Doppelte Dateien…** (^D) sucht in der aktuellen Ansicht nach Dateien mit
gleichem Inhalt. Damit das auch auf einem ST erträglich bleibt, geht DxMap in Stufen vor
und liest nur, was nötig ist:

1. Gleiche Größe – das steht schon im Scan, es wird nichts gelesen. Dateien unter 1 KB
   und leere Dateien bleiben außen vor.
2. CRC32 der ersten 4 KB – trennt die meisten Kandidaten mit wenig Lesen.
3. CRC32 der ganzen Datei.
4. Byte-für-Byte-Vergleich – erst danach gilt eine Datei als doppelt, eine zufällig
   gleiche Prüfsumme führt also nie zu einem falschen Treffer.

Unter MiNT werden harte Links (dieselbe Datei unter zwei Namen) nicht als Doppel gezählt.
Sind mehr als 2 MB an Kandidaten zu prüfen, fragt DxMap vorher nach und nennt Anzahl und
Umfang – auf einem ST kann die Suche dann lange dauern. Während der Suche zeigt die
Statuszeile den Fortschritt, **Esc** bricht ab.

Das Ergebnis erscheint in einem eigenen Fenster: oben eine Summenzeile (Gruppen und
verschwendeter Platz), darunter die Gruppen, nach verschwendetem Platz sortiert (Größe ×
(Anzahl − 1)), jeweils mit ihren Dateien, die Pfade relativ zur durchsuchten Ansicht. Ein
Klick auf eine Datei wählt sie in der Treemap, ein Rechtsklick öffnet das Datei-Popup
(Kopieren, Verschieben, Löschen…). Gelöschte oder verschobene Dateien verschwinden aus der
Liste, Gruppen mit nur noch einer Datei ebenso; ein neuer Scan leert das Fenster.

### Farben, Alter, Filter und freier Speicher

**Farben…** öffnet ein Fenster mit den zwölf Dateitypen (Programme, Archive/Disk-Images,
Konfiguration, Bilder, Musik/Klang, Video/Animation, Texte/Dokumente, Quelltexte,
System/Treiber/Fonts, Daten, Temporär/Backup, ohne Endung). Für jeden Typ wählt eine
Popup-Liste eine von zwölf Farben (Grau, Rot, Orange, Gelb, Gelbgrün, Grün, Türkis, Cyan,
Himmelblau, Blau, Violett, Magenta). **Standard** stellt die Voreinstellung wieder her,
**Sichern** übernimmt und speichert in `DXMAP.INF`. Dateien mit unbekannter Endung
behalten ihre aus dem Namen berechnete Farbe.

**Nach Alter färben** (A) färbt nach dem Änderungsdatum: Rot bis 1 Woche, Orange bis
1 Monat, Gelb bis 6 Monate, Gelbgrün bis 1 Jahr, Grün bis 2 Jahre, Cyan bis 5 Jahre,
Blau älter, Grau ohne Datum.

**Filter…** (F) zeigt nur einen Dateityp (oder *Unbekannte Endung*) farbig; alles
andere wird hell gezeichnet. Die Statusleiste meldet Anzahl und Gesamtgröße der
gefilterten Dateien. *Alle anzeigen* hebt den Filter auf.

**Freien Speicher zeigen** (standardmäßig aus): Wird ein ganzes Laufwerk gescannt
(z. B. `C:\`), erscheint der freie Platz als schraffierte Kachel. Der Titel zeigt dann belegten und freien
Platz. Für `U:\` unter MiNT und für einzelne Ordner entfällt die Kachel.

### Ordner neu einlesen, Suchen, Exportieren

**Ordner neu einlesen** (Rechtsklick) liest nur diesen Ordner samt Unterordnern neu
ein; Größen und Sortierung der übergeordneten Ordner werden angepasst. Bei langen
Scans spart das viel Zeit, wenn sich nur ein Teil geändert hat.

**Suchen…** (^F) öffnet ein Fenster mit einem Eingabefeld. Gesucht wird ohne Rücksicht
auf Groß-/Kleinschreibung nach Datei- und Ordnernamen, die den Text enthalten. Treffer
erhalten in der Treemap einen gelben Rahmen (Monochrom: gestrichelt), ebenso graue
Ordnerkacheln, in denen Treffer stecken. DxMap springt zum ersten Treffer; **N** geht
zum nächsten. *Aufheben* entfernt die Markierungen.

**Liste exportieren…** (^L) schreibt alle Ordner und Dateien der aktuellen Ansicht in
eine Textdatei, eine Zeile pro Eintrag: `Bytes;Art;Pfad` mit `D` für Ordner und `F`
für Dateien. Die Datei lässt sich in jede Tabellenkalkulation laden.

### Einstellungen

*Datei → Einstellungen…* öffnet ein eigenes Fenster:

- **Ordnerränder anzeigen** – Ordner bekommen einen 1-Pixel-Rahmen
- **Kissen-Schattierung (Farbmodus)** – nur ab 256 Farben wählbar
- **Mindestgröße** – Popup-Liste 1 bis 16 Pixel (1 = jede Datei einzeln)
- **Sprache** – *Automatisch*, *Deutsch* oder *English*; wirkt sofort nach *OK* bzw.
  *Sichern*. *Automatisch* richtet sich nach dem `_AKP`-Cookie, auf TOS ohne Cookie
  (1.x–3.x) nach der Länderkennung im TOS-Header: Deutsch bei deutscher oder
  Schweizer Kennung, sonst Englisch. Beim Umschalten werden Menü, Titel und
  Statusleiste neu aufgebaut; offene Fenster wie *Farben* oder *Info* schließen sich
  und erscheinen beim nächsten Öffnen in der neuen Sprache
- **Versteckte Dateien mitzählen** – gilt ab dem nächsten Scan
- **Nicht scannen** – Ausschlussliste, durch `;` getrennt. Ein Eintrag mit `:` oder
  `\` ist ein vollständiger Pfad (`U:\PROC`), sonst ein Ordnername, der überall
  übersprungen wird (`.git`). Voreinstellung: `U:\PROC;U:\KERN;U:\DEV`

**OK** übernimmt, **Abbruch** verwirft, **Sichern** übernimmt und schreibt
`DXMAP.INF` in das Verzeichnis, aus dem DxMap gestartet wurde, einschließlich Position
und Größe des Hauptfensters. Existiert die Datei, wird beim Beenden nur die
Fensterposition (und die der Legende) darin aktualisiert. Die Datei wird beim Start gelesen und ist eine
einfache Textdatei:

```
; DxMap settings
dirs=1
cushions=1
hidden=1
minpx=2
agecolor=0
free=0
lang=0
exclude=U:\PROC;U:\KERN;U:\DEV
win=40,60,560,300
legend=1,420,40
color0=0
color1=1
...
color11=11
```

### Titel-, Pfad- und Statusleiste

Oben im Fenster, unter der Menüzeile, steht die Pfadleiste, z. B. `C:\ > GAMES > DEMOS`. Jeder Teil ist
anklickbar; ist der Pfad zu lang, werden mittlere Teile durch `...` ersetzt.

Der Fenstertitel zeigt den angezeigten Ordner mit Gesamtgröße sowie die Zahl der
Dateien und Ordner darin, z. B. `DxMap: C:\GAMES  (12.3 MB, 8459 Dateien, 1009 Ordner)`.
Nach dem Hineinzoomen gelten die Angaben für den gezoomten Ordner.

Die Statusleiste unten im Fenster ist zweizeilig. Sie zeigt die Datei bzw. den
Ordner unter der Maus, sonst die Auswahl (wie bei GdMap):

```
  12.3 MB  DEMOS\
 504.6 KB  ATARI\SCREENS\INTRO.PI1
```

Oben steht der Ordner direkt in der aktuellen Ansicht, der den Eintrag enthält, unten
der Eintrag selbst mit seinem Pfad ab diesem Ordner, jeweils mit Größe. Während des
Scans steht oben die Zahl der Dateien und Ordner; Meldungen (Ergebnis einer
Dateioperation, Mindestgröße …) erscheinen oben, der Eintrag dann unten mit vollem Pfad.
Ohne Auswahl zeigt sie die Scan-Dauer. Mit **T** kommen rechts oben die Messwerte für
Scan, Sortieren, Layout und Zeichnen sowie die Zahl der Kacheln dazu.

## Herunterladen

Fertige Programme gibt es unter
[Releases](https://github.com/ragnar76/dxmap/releases), als ZIP-Archiv je Prozessor:

| Archiv | für |
|---|---|
| `dxmap-<version>-68000.zip` | jeden 68000 aufwärts (ST/STE, TT, Falcon, Milan, Hades, EmuTOS …) |
| `dxmap-<version>-68020-060.zip` | 68020–68060 (TT, Falcon, Hades, Milan, ARAnyM) |
| `dxmap-<version>-coldfire.zip` | ColdFire V4e (FireBee) |

Jedes Archiv enthält einen Ordner `DXMAP` mit dem Programm `DXMAP.PRG`, dieser
Anleitung auf Deutsch (`LIESMICH.MD`) und Englisch (`README.MD`) sowie dem Lizenztext
(`LICENSE.TXT`).

## Selbst bauen

Benötigt wird die m68k-atari-mint-Cross-Toolchain mit

- [MiNTLib](https://github.com/freemint/mintlib)
- [GEMlib](https://github.com/freemint/gemlib)
- WinDom 2.0.1 (`libwindom`)
- LDG (`libldg`)

```sh
make            # baut build/dxmap.prg, build/dxmap020.prg und build/dxmapcf.prg
make dist       # dazu die Release-Archive in dist/ (ein ZIP je Prozessor)
make clean
```

Die Objektdateien landen je Prozessor in `build/68000`, `build/020` und `build/cf`;
`make` übersetzt nur geänderte Dateien neu. Das Menü und alle Fenster sind im Code
aufgebaut, eine RSC-Datei gibt es nicht. Der Quelltext liegt in `src/`:

| Datei | Inhalt |
|---|---|
| `dxmap.h` | gemeinsame Typen, Makros, Variablen und Funktionen |
| `main.c` | Start, Ereignisschleife, Tastatur und Maus, Fenstergeometrie |
| `scan.c` | Baumknoten, Speicherpool, Ordner lesen, (Neu-)Scan |
| `layout.c` | Squarified-Treemap: Kacheln und Ordnerrahmen |
| `draw.c` | Farben, Kissen, Fenster zeichnen, Pfadleiste, Statusleiste, Titel |
| `menu.c` | eigene Menüzeile im Fenster |
| `view.c` | Zoom und Verlauf, Auswahl, Suche, Filter, Altersfarben, freier Speicher |
| `lists.c` | Listenfenster (größte Dateien, Baumansicht) und Export |
| `legend.c` | Legendenfenster: Dateitypen bzw. Altersstufen mit Anzahl, Größe, Anteil |
| `dup.c` | Suche nach doppelten Dateien (Größe, CRC32, Byte-Vergleich) und Ergebnisfenster |
| `settings.c` | Sprache, Einstellungs- und Farbfenster, DXMAP.INF |
| `fileops.c` | Datei- und Ordneroperationen: Popups, Ziel, Kopieren, Verschieben, Löschen |
| `desktop.c` | AV-Protokoll, VA_START, Drag & Drop |
| `textwin.c` | Textfenster (Info, Scan-Details) |
| `util.c` | kleine Helfer: Größen, Pfade, Namen, Meldungen |

Weitere Ordner: `docs/` (englische Anleitung, offene Punkte), `build/` und `dist/`
(Bauergebnisse, nicht im Repository).

## Copyright und Lizenz

Copyright © 2026 Bernd Mueller

DxMap ist freie Software: Sie dürfen es unter den Bedingungen der
**GNU General Public License**, wie von der Free Software Foundation veröffentlicht,
weitergeben und/oder ändern, entweder gemäß **Version 3** der Lizenz oder (nach Ihrer
Wahl) jeder späteren Version. Den vollständigen Text enthält die Datei
[`LICENSE`](LICENSE).

DxMap wird in der Hoffnung verbreitet, dass es nützlich ist, aber **ohne jede
Gewährleistung** – sogar ohne die implizite Gewährleistung der Marktreife oder der
Eignung für einen bestimmten Zweck. Dateioperationen (Kopieren, Verschieben,
Löschen) erfolgen auf eigenes Risiko.

DxMap wird statisch gegen **WinDom** (© WinDom-Autoren, GNU LGPL 2.1), die
**GEMlib** und die **MiNTLib** gelinkt. Deren Lizenzen gelten für die jeweiligen
Teile; da der vollständige Quelltext von DxMap offenliegt, lassen sich die
Programme jederzeit gegen geänderte Versionen dieser Bibliotheken neu linken.
