# USB-Protokoll des IRIScan Pro 5

[English](protocol.md) | **Deutsch**

Abgeleitet aus zwei Originaltreibern, ohne Zugriff auf ein echtes Gerät:

| Kürzel | Modul | Herkunft |
|---|---|---|
| **I** | `IRIScanPro5.dylib` (macOS, mit Funktionsnamen) | IRIS-Paket `IRIS-Scanner-Pro5_cd22n21.pkg` |
| **A** | `AD215_x64.so`, `libsane-avision_adv` (Linux) | Avision-Paket 0.1.0.26090 |
| **M** | Mitschnitt von A gegen den simulierten Scanner | `re/mitschneiden.sh` |

**Einstufung.** *Code*: steht so im Originalmodul. *Mitschnitt*: zusätzlich beim laufenden Original beobachtet.
*Vermutet*: nicht gesichert, am Gerät zu prüfen. Der Simulator ist aus denselben Erkenntnissen gebaut; „Mitschnitt“
belegt, was der Originaltreiber sendet, nicht wie das echte Gerät antwortet.

Mehrbytewerte sind Big Endian, Offsets hexadezimal.

## Gerät
USB `0a38:0163`, Klasse 255, Bulk IN `0x81`, Bulk OUT `0x02`, Interrupt IN `0x83` (8 Byte). Quelle: Deskriptor in der
Mailingliste sane-devel (06/2024), ID auch in `IRIScanPro5.inf`. Welche ID die Variante „Pro 5 File“ hat, ist offen.

## Übertragung (I/A `CUsbIO::DoIo`, M)
1. Befehl: 12 Byte per Control-OUT, `bmRequestType 0x40`, `bRequest 4`, `wValue = wIndex = 0`.
2. Daten per Bulk IN oder OUT, falls vorgesehen.
3. Status: 3 Byte per Bulk IN: Kennung (2), Ergebnis (1). `0` = gut, `2` = Meldung mit `E3` abholen.

**Kennung.** Bytes 1–2 jedes Befehls, der Status- und der meisten Datenantworten. Das Programm übergibt sie an
`AVInitializeDriver`: IRIS `2200`, Avision `EAA9` (Code). Das Backend nutzt `2200` und versucht bei Fehlschlag `EAA9`.
Dass der Pro 5 auf `2200` hört, ist aus dem IRIS-Programm geschlossen, am Gerät aber ungeprüft.

## Befehle
| Byte 0 | Zweck | Parameter |
|---|---|---|
| `E2` | Inquiry | Länge in 9–a; erst 5 Byte, dann die Länge aus Antwort 3–4 |
| `E3` | Request Sense | Byte a = `2C` |
| `E4` | Set Window | Länge in 8–a = `60` |
| `E6` | Reserve | Byte b: `02` Auftrag beginnen, `00` Blatt einziehen |
| `E7` | Release | Byte b: `00` Blatt beenden, `02` Auftrag beenden |
| `E8` | Papier im Einzug? | Byte a = `05`; Antwort Byte 4 Bit 0 |
| `A8` | Daten lesen | Art in 3–4, Länge in 7–a |
| `AA` | Daten senden | wie `A8` |

| Art | Richtung | Inhalt |
|---|---|---|
| `00` | lesen | Bilddaten, je `40000` Byte, ohne vorangestellte Kennung |
| `60` | lesen | Kalibrierbedarf, `24` Byte; Byte 8 = `03`: keine Kalibrierung nötig |
| `61`/`82` | lesen/senden | Weißabgleich: Rohdaten / Korrekturwerte |
| `69` | lesen | NVRAM (Zähler); Avisions Programm liest ihn, dieses Backend nicht |
| `81` | senden | Gammatabelle je Kanal: `00 00 01 01 08 00 <Kanal> 08` + 256 Byte |
| `8B` | senden | `00 00 01 84` + Quantisierung Leuchtdichte (64) + Farbe (64), **zeilenweise**, nicht Zickzack |
| `A0` | lesen | Bereitschaft; Byte 4 = `01` bereit |
| `A1` | lesen | Taste, `14` Byte |
| `B2` | lesen | Duplex-Übertragungsart in Byte 4 (nur bei Duplex) |

**Nicht umgesetzt und nicht umzusetzen:** NVRAM-Schreiben, Firmware-Update, Ändern der Tastenanzeige.

## Ablauf (M)
```
E2(5) E2(voll)                                       beim Öffnen
E8  E6(02)  A8/A0  E4  [A8/B2 bei Duplex]  AA/8B  A8/60  AA/81 ×3
E6(00)  A8/00 … bis Seitenende  E7(00)  E8           erstes Blatt
E4  AA/81 ×3  A8/60  E6(00)  A8/00 …  E7(00)  E8     jedes weitere Blatt
E7(02)                                               Ende
```
Nach einem Stau folgen `E7(00)` und `E7(02)`.

## Meldungen (`E3`, `2C` Byte; I/A `ProcessSense`)
| Offset | Inhalt |
|---|---|
| 4, 5, 7–8 | Art, Schlüssel (untere 4 Bit), Code |
| 9–c | gültige Byte im letzten Block |
| 13, 17, 1b | Breite, Zeilen, Bytes der Seite (je 32 Bit) |
| 1f | JPEG-Restart-Intervall (16 Bit, darf 0 sein) |
| 21 | Bytes je Zeile |

`8001`/`8009` Stau, `8002` Klappe offen, `8003` kein Papier, `8004` Seitenende, `8005` Doppeleinzug, `8016` Seitenende mit
Doppeleinzug, `801c` Schräglauf, `8022` Vorderseite fertig, `8026` Stapelende. Schlüssel `b` = Abbruch am Gerät.

## Fenster (`E4`, `60` Byte; I/A `GetWindowDescriptor`, M)
| Offset | Inhalt | Wert |
|---|---|---|
| 0, 2, 3, 5 | Kennung, Version, Länge, Maßeinheit | `2200`, `02`, `0060`, 300 |
| 7, b, f, 13 | links, oben, Breite, Länge in 1/300 Zoll | 0, 0, volle Breite, volle Länge |
| 17, 19 | Auflösung x, y | |
| 1b, 1f, 23 | Pixel, Zeilen, Bytes je Zeile | |
| 27 | Bildart | `80` JPEG-Farbe, `10` Grau, `40` Farbe roh |
| 2b | Seiten | 1 vorn, 4 Duplex, 5 hinten |
| 2d, 2e, 2f | Kompression, Art, Stufe | `03`, `02` Farbe / `04` Grau, `84` |
| 32, 33 | Kontrast, Helligkeit | `80` neutral |
| 35, 36, 38 | Lichter, Schatten, Schwelle | `ff`, `00`, `80` |
| 3b, 3e, 3f | Hintergrundzeilen, Schalter, Einzug | `01`, `10` = Doppeleinzug erkennen, `05` |

Der Originaltreiber fordert immer die volle Fläche an und schneidet im Rechner zu; S/W holt er als Grau-JPEG. Das Backend
macht es genauso. Geräteauflösung: bis 200 dpi 300×200, bis 300 dpi 300×300, darüber 600×600.

*Lange Seiten*: Das Backend setzt nur eine größere Länge. Ob das Gerät dafür weitere Angaben braucht (die Inquiry verweist
bei `30` auf eine Tabelle), ist **vermutet**.

## Bilddaten
JPEG-Entropiedaten **ohne Kopf**, Standard-Huffman-Tabellen, Farbe YCbCr mit 2×1-Unterabtastung (Code, `JDT`-Klasse). Maße und
Restart-Intervall stehen erst in der Meldung am Seitenende; deshalb wird die Seite gesammelt und danach dekodiert.

Meldet das Gerät keine Größe, gilt das Ende der Daten als Papierende. Beschädigte Daten im angeforderten Bereich führen zum
Fehler. **Grenze:** Nutzt das Gerät keine Restart-Marken (Intervall 0), erkennt libjpeg manche Schäden nicht.

Reihenfolge bei Duplex, Antwort `B2` Byte 4 (Code):
`0`/`7` Blöcke abwechselnd vorn/hinten; `4`–`6` erst ganz vorn, dann ganz hinten; `1`–`3` zeilenweise verschränkt (nicht
umgesetzt, klare Meldung). Welche Art der Pro 5 meldet, ist offen; Vorgabe im Originalmodul ist 7.

## Inquiry, Version 2 (I `Inquiry2ToScannerDeviceAbility200`)
`08`/`0a`/`0c` Offsets von Hersteller/Modell/Firmware; `18`/`1b` größte Breite/Länge (24 Bit, 1/300 Zoll); `28`/`2a` kleinste;
`33`–`35` Bildarten; `36` Bauart; `38` Seitenarten; `3a` optische Auflösung; `4c` Tasten; `4d` Ultraschallsensoren;
`59` Bit 0 Doppeleinzug-Erkennung; `7d` Bit 5 Tasten per Abfrage `A1` statt Interrupt.

## Tasten (I `_AVReadPushButton`)
Beide Wege liefern dieselbe Struktur (bei `A1` ab Byte 4): Zustand (1), Tastenindex (5), Funktionsnummer (1).
Die Codes der einzelnen Tasten sind **unbekannt**; `iriscan-buttons --show` gibt sie aus.

## Kalibrierung
Verlangt das Gerät einen Weißabgleich (`A8/60` Byte 8 ≠ 3), liest der Originaltreiber Rohdaten, mittelt je Pixel ohne das
hellste Drittel und sendet Korrekturwerte. Den Kopf der Sendung schreibt er offenbar fehlerhaft (Werte überdecken sich),
sodass sich das richtige Format ohne Gerät nicht bestimmen lässt. Das Backend sendet daher nichts und gibt einen Hinweis aus.
