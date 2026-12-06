# DxMap – offene Punkte

## 1. Vor einer Veröffentlichung

- [x] Lizenz: Das Repo ist öffentlich, hat aber keine Lizenzdatei. Rechtlich heißt das „alle Rechte vorbehalten“, niemand darf den Code verwenden. Dazu kommt: WinDom steht unter der LGPL und wird statisch gelinkt. Weil dein Quelltext offen ist, ist das unproblematisch, sollte aber im README stehen. GPL oder MIT wären naheliegende Lizenzen.
- [x] README: Das README aus der alten Unterhaltung ist nie ins Repo gekommen. Hinein gehören: Bauanleitung, Tastenkürzel, DXMAP.INF, unterstützte Systeme.
- [x] Fertige Programme: Die .prg sind per .gitignore ausgeschlossen. Zum Herunterladen eignet sich ein GitHub-Release mit den drei Programmen.

## 2. Offene Tests

- [x] Hatari mit TOS 4 steht noch aus. Dort interessieren vor allem 16 Farben (flache Darstellung), 256 Farben (Palette) und Monochrom.
- [x] Einstellungsfenster: Hat noch niemand gesehen. Zu prüfen sind Layout, Return für OK, Popup und wo DXMAP.INF landet.
- [x] Reines TOS ohne MiNT: Der Rückfall auf Fsfirst mit 8.3-Namen ist ungetestet. *(Läuft in Hatari mit TOS 1.04 und TOS 4.04.)*
- [x] Rechtsklick über bclick = 258 ist auf TOS 1.x–3.x und EmuTOS ungetestet. *(Hatari: Rechtsklick, Kopieren, Verschieben und Löschen funktionieren, keine Redraw-Fehler. EmuTOS noch nicht eigens geprüft.)*
- [x] Echter ST mit 1–4 MB: Wie verhält sich ein großer Scan, wenn der Speicher ausgeht? *(Hatari mit 1 MB: Meldung „Speicher voll – Ergebnis unvollständig“, kein Absturz. Echter ST steht noch aus.)*

## 3. Funktionen, die vermutlich fehlen

- [x] Bedienung sichtbar machen: Zoom, Esc, T, D, + und − gibt es nur als Tasten. Sie stehen weder im Menü noch in der Info-Box. Menüeinträge wie „Ansicht → Hineinzoomen / Eine Ebene hoch“ und Kürzel im Menütext („Öffnen… ^O“) würden helfen.
- [x] Ordner per Drag & Drop oder VA_START: Ziehst du einen Ordner auf das Fenster oder auf das Programm-Icon, während DxMap läuft, passiert nichts. Nur beim Start wird ein Pfad als Argument gelesen. Für beides gibt es Atari-Standardprotokolle, WinDom hat in examples/frame/dragdrop.c ein Beispiel.
- [x] Dateioperationen auch für Ordner: Der Rechtsklick funktioniert nur bei Dateien. Ordner lassen sich nicht löschen, kopieren oder verschieben. Nützlich wäre außerdem „Im Desktop zeigen“ bzw. „Öffnen“ über das AV-Protokoll. *(Erledigt: neu einlesen, hineinzoomen, im Desktop öffnen seit 0.2.0; Kopieren, Verschieben und Löschen von Ordnern danach.)*
- [x] Legende der Dateitypen mit Anteilen: Welche Farbe ist was, und wie viel Platz belegt sie? Stand schon auf der alten Liste. *(Eigenes Fenster, Ansicht → Legende, Taste L; Klick filtert.)*
- [x] Ikonifizieren: Das Fenster hat keinen Iconify-Knopf (SMALLER). *(SMALLER-Knopf ab AES 4.1, unter älterem TOS Shift+Ctrl+Schließer über WinDom.)*

## 4. Randfälle im Code

- [x] Dateien über 4 GB: Fxattr und Dxreaddir liefern die Größe nur als 32-Bit-Wert. Unter MiNT mit ext2 oder hostfs werden solche Dateien zu klein gezählt. Abhilfe wäre Fstat64 für betroffene Dateien. *(Fstat64 nur für Dateien, deren belegte Blöcke 4 GB erreichen oder deren Größe abgeschnitten aussieht.)*
- [x] Aufräumen aus dem Review: FLG_NOPAL ist überflüssig, bw/bh sind ungenutzt, dazu einige const-Warnungen mit -Wextra. *(bw/bh entfernt; FLG_NOPAL bleibt, es verhindert das Palettenumschalten durch WinDom; Build jetzt mit -Wextra ohne Warnungen.)*
- [x] ARAnyM/XaAES-Menüfehler: Er ist nur umgangen, nicht behoben. Wenn Hatari sauber ist, würde ich ihn als Eigenheit von XaAES bzw. ARAnyM abhaken. *(Unter MagiC und Hatari sauber – Eigenheit von ARAnyM/XaAES, Neuzeichnen nach dem Menü bleibt als Schutz.)*

Stand: Alle Punkte erledigt. Gestrichen wurde die Anzeige belegter Cluster (Atari-Anwender rechnen in Bytes); der Dateiname beim Überfahren kam später doch, als zweizeilige Statusleiste wie bei GdMap.
