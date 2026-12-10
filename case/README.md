# Gehäuse für das P4-Panel: Wand, Tisch, Hand (3 mm Holz)

Rahmen 256 × 164 mm, 45 mm von der Wand bis zur Vorderkante. Teileübersicht: `p4-sheets.png`, Aufbau: `p4-exploded.png`.

**Drei Arten, es zu benutzen, ohne Werkzeug:**
- Wand: in die Wandplatte hängen (ansetzen, 8 mm nach unten schieben)
- Tisch: 8 mm anheben, abnehmen, die zwei Füße an den Rippen nach hinten klappen bis zum Anschlag. Es steht auf der unteren
  Rahmenkante und den Füßen, 18° geneigt (`p4-table.png`)
- Hand: Füße eingeklappt lassen (`p4-back.png`)

Alle Platten sind von vorn gesehen gezeichnet: Was beim Schneiden oben liegt, zeigt später in den Raum.
Alle Maße stehen oben in `p4_case.py`; nach Änderungen `python p4_case.py` starten.

Die Displaymaße stammen aus der Waveshare-Zeichnung (239 × 147 mm, R2, 10,8 mm mit den Gewindebolzen).

**Einbaulage:** Das Display gehört so in den Rahmen, dass seine Anschlüsse von vorn gesehen **links** liegen (von hinten
rechts), der DSI-Anschluss oben, der 5-V-Stecker unten. Dann liegt DSI fast auf Höhe der LCD-Buchse am P4. Nur so
passen die vier Schraubenlöcher. Steht das Bild auf dem Kopf: im Panel unter MORE → Screen "Turn 180°".

## Maße
Gemessen: Holz 3 mm, P4 mit PoE-Modul zusammen unter 20 mm, Flachkabel 100 mm (gebraucht werden gut 80 mm),
Lautsprecher 30 × 20 mm. Angenommen: 5 mm Abstandshalter unter dem P4 (`FOOT`).

## Erst auf Papier prüfen
`p4-paper.pdf` in 100 % ("Tatsächliche Größe") auf A4 drucken und den 100-mm-Strich nachmessen. Dann:
- Display auf die Seite mit dem Rahmen legen: Das Glas muss in den inneren Ausschnitt passen, rundum 0,15 mm Luft.
  Nur der vorderste Rahmen ist so eng, die drei dahinter haben 0,5 mm Luft. Klemmt das Glas, innen leicht nachschleifen.
- Den vordersten Rahmen gibt es in drei Weiten, außen immer gleich (255,6 × 163,6 mm). Das Glas meines Displays war
  kleiner als in der Waveshare-Zeichnung, gepasst hat erst der engste. Das Glas also nachmessen und den passenden wählen:

  | Datei | Ausschnitt | gegenüber Rahmen 1 |
  |---|---|---|
  | `p4-1.svg` (Rahmen 1) | 239,3 × 147,3 mm | – |
  | `front-0.25.svg` | 238,8 × 146,8 mm | rundum 0,25 mm enger |
  | `front-0.50.svg` | 238,3 × 146,3 mm | rundum 0,5 mm enger (passte bei mir) |
- Rückplatte (von vorn gezeichnet) ausschneiden und hinten ans Display halten: vier Gewinde, DSI und 5 V müssen frei liegen.
- P4 (WIFI6-DB, 52 × 50 mm, Löcher 47,1 × 45,1 mm) auf den Umriss "P4 board" und auf den Boxboden legen: vier Löcher, LAN, USB-A, USB-C. Boxwände an die Buchsen halten: USB-C, microSD, LAN, USB-A.

Die Holzstärke mit dem Messschieber an mehreren Stellen messen. Liegt sie unter 2,9 oder über 3,1 mm, `T` ändern
und neu erzeugen, sonst sitzen die Zinken zu locker oder gehen nicht zusammen.

## Schrauben
- Box am Rahmen: 4 × M3 × 10 mit Muttern (nicht länger als 12, dahinter liegt das Display)
- Füße: 2 × M3 × 16 Zylinderkopf (Kopf höchstens 5,6 mm), je 2 dünne Scheiben und eine selbstsichernde Mutter
- Akkudeckel: 4 × M3 × 12 mit Muttern. **Nicht länger**, sonst drücken sie in Richtung Display
- P4 in der Box: 4 Abstandshalter 5 mm, Schrauben passend zur Platine
- Display: 4 × M2,5 × 8, dazwischen je etwa 1,2 mm Unterlegscheiben (12 mm Tasche, 10,8 mm Display). Vorher die
  Gewindetiefe prüfen: Die Schraube darf nicht weiter als etwa 4 mm in den Bolzen
- Wand: 4 Schrauben 4 mm mit Dübeln

## LightBurn
Wie beim Phosphor-Gehäuse: SVG importieren, "Innere Formen zuerst schneiden", Kerf Offset mit `fit-test.svg` einstellen.

## Zusammenbau
1. Rahmen 2, 3, 4 und Rückplatte mit 3-mm-Dübeln in den Ecklöchern ausrichten und verleimen, vorn Rahmen 1 (ohne Löcher).
2. `dock` hinten mittig auf die Rückplatte leimen (Löcher über die Sechsecke). Dann von vorn 4 M3-Muttern in die
   Sechsecke drücken und mit einem Tropfen Kleber sichern.
3. Je zwei Rippen aufeinander leimen: innen (zur Box) die mit dem großen Loch, außen die mit dem kleinen. In die Schlitze der
   Rückplatte leimen, Haken zeigen nach unten.
   Füße: je zwei aufeinander leimen. Schraube von innen durch die Rippe stecken, der Kopf versinkt im großen Loch. Außen
   Scheibe, Fuß, Scheibe, Mutter. Die abgeschrägte Ecke liegt oben und zeigt zum Display, sie ist der Anschlag. Die Mutter so
   fest ziehen, dass der Fuß eingeklappt von selbst hält. Das kommt vor dem Akku, später ist der Kopf rechts verdeckt.
   Auf die Fußspitzen etwas Gummi oder Schrumpfschlauch.
   Akkufach (nur wenn gewünscht): vier Pfosten aus je A, B, C, D leimen (A an der Rückplatte, B mit Sechseck und Mutter).
   Mit dem Deckel als Schablone auf die Rückplatte leimen: rechts zwischen Box und Rippe, von vorn gesehen.
4. Box erst trocken um den P4 stecken und prüfen, dass jeder Anschluss vor seinem Loch sitzt. Dann verleimen: vier Wände, Boden, dann `collar` über die langen Zapfen schieben. Die Zapfen stehen danach 3 mm
   über und rasten im `dock` ein.
5. P4 in die Box schrauben: Platinenunterseite zum Boden, USB-C oben, LAN unten.
6. Display von vorn einlegen, von hinten anschrauben, mit Scheiben bündig einstellen. Den kleinen Lautsprecher oben
   neben dem USB-C-Stecker aufkleben (`p4-back.png`). Die unteren Displayschrauben erreicht man mit ausgeklappten Füßen.
7. Das Flachkabel zuerst in den P4 stecken, das andere Ende durch den Kanal ins Fenster fädeln. Box aufstecken und mit
   4 Schrauben sichern. Erst dann das Kabel durch das Fenster in den DSI-Anschluss stecken, ebenso den 5-V-Stecker.
   Zum Abnehmen umgekehrt: erst am Display lösen, dann die Box abschrauben.
8. Wandplatte aus A, B und C verleimen (A mit den kurzen Schlitzen zeigt in den Raum, Lage wie in `p4-sheets.png`)
   und waagerecht anschrauben. Rahmen ansetzen und 8 mm nach unten schieben. Die Haken stehen 8 mm über: 3 mm gehen
   durch A, der Rest greift dahinter in die Tasche aus B und C, 1 mm bleibt Luft zur Wand (`p4-hook.png`).

## Auf dem Tisch
Ein LAN-Stecker hat unter dem Rahmen zu wenig Platz für das Kabel, also Akku oder USB-C (oben an der Box).

## Akku (optional)
Das Fach ist 57 mm breit, 84 mm lang und 12 mm hoch. Es passt für die üblichen 5000-mAh-Zellen **mit Schutzschaltung**:
955465, 955565, 105575 und 105080 (die Zahlen sind Dicke × Breite × Länge: 9,5 × 54 × 65 mm usw.).

Der Deckel ist nach oben 20 mm länger als das Fach. Dort klebt das HW-775, und die USB-C-Buchsenplatine (14 × 20 mm)
wird mit zwei M2,5 festgeschraubt, Buchse zur P4-Box hin. Einzeln zum Nachschneiden: `cover.svg`.

Lader mit 5-V-Wandler, aufgeklebt über dem Fach neben dem USB-C-Stecker (Platz 56 × 40 mm, 20 mm hoch):
- **HW-775 zum Anlöten** (IP5306, 25 × 16 mm, 5 V bis 2,4 A, lädt mit bis zu 2,1 A). Lötpunkte laut github.com/ccadic/HW775,
  Bauteile oben, Lötpunkte rechts, von oben nach unten: OUT 5 V, GND, BAT+, GND, GND, VIN. Mit dem Aufdruck der eigenen Platine
  vergleichen! VIN und GND an eine USB-C-Buchsenplatine mit zwei 5,1-kΩ-Widerständen (CC1, CC2), BAT+ und GND an den Akku, OUT
  und GND an einen USB-C-Stecker mit Kabel für den P4. Adern mindestens 0,5 mm² (AWG 20), alles kurz.
  Erst auf dem Tisch testen: USB-C abziehen und anstecken, läuft das Panel weiter? Nach einer halben Stunde: wie warm ist sie?
- DFRobot DFR0446: 35 × 30 mm, 5 V bis 2,3 A. Akku an JST-PH, USB-A-Ausgang über ein kurzes Kabel zum USB-C des P4.
  Geladen wird über Micro-USB. Mit einem Adapter Micro-USB-Stecker auf USB-C-Buchse ist auch das USB-C; er braucht
  5,1-kΩ-Widerstände, sonst laden reine USB-C-Netzteile nicht
- AmpRipper 4000: 55 × 39,6 × 8,6 mm, 5,2 V bis 4 A, USB-C. Lädt mit 3 A, das ist für viele 5000-mAh-Zellen zu viel:
  vorher im Datenblatt der Zelle nachsehen und den Widerstand passend tauschen

Im Betrieb wird nichts umgesteckt: Modul, Akku und P4 bleiben fest verbunden, von außen gibt es nur die eine
USB-C-Buchse. Steckt dort ein Netzteil (5 V, 3 A), versorgt das Modul das Panel und lädt gleichzeitig den Akku. Ohne Netzteil
kommt der Strom aus dem Akku. Ob das Panel beim Abziehen ohne Neustart weiterläuft, ist nicht geprüft.
Ohne Akku das Fach einfach leer lassen und USB-C direkt an den P4 stecken.

Aus- und Einschalten: Kabel mit Schalter zum P4 oder ein Schalter (mindestens 4 A) in der Plusleitung des Akkus. Nur der
zweite trennt den Akku ganz; zum Laden muss er an sein.
- **Vor dem ersten Anschließen Plus und Minus am Akkustecker nachmessen**, die Belegung ist nicht genormt.
- Vor dem P4 die Ausgangsspannung messen: 5,0 bis 5,25 V. Den Ladestrom des Moduls mit dem Datenblatt der Zelle vergleichen
  (der DFR0446 lädt mit bis zu 2,5 A, einige 5000-mAh-Zellen erlauben nur 1 bis 2,5 A).
- USB-C und PoE dürfen gleichzeitig stecken. Laut Schaltplan sitzt zwischen USB-C und VCC_5V ein Transistor als Schutz
  gegen Rückstrom (Q2 AO3401 mit U13 MMDT3906DW), das PoE-Modul geht direkt auf VCC_5V. An der Wand den Schalter trotzdem
  aus, sonst kann sich der Akku leeren.
- Den 5-V-Eingang des Moduls nie aus dem P4 speisen, sonst lädt sich der Akku im Kreis.
- Zum Flashen über USB-C das Akkukabel abziehen.
- Die Zelle mit dünnem Schaumstoff locker einlegen, nicht klemmen, nie durchbohren. Wird sie dick: nicht mehr benutzen.
- Der Batterieanschluss auf dem P4 ist nur für die Uhr.

## Antenne
Die Klebeantenne außen auf die Seitenwand der Box kleben, nie auf oder direkt an das Blech des
Displays. Das Kabel geht durch den breiteren Lüftungsschlitz in der Seitenwand.
