# USB protocol of the IRIScan Pro 5

**English** | [Deutsch](protocol.de.md)

Derived from two vendor drivers, without access to a real device:

| Short | Module | Source |
|---|---|---|
| **I** | `IRIScanPro5.dylib` (macOS, with function names) | IRIS package `IRIS-Scanner-Pro5_cd22n21.pkg` |
| **A** | `AD215_x64.so`, `libsane-avision_adv` (Linux) | Avision package 0.1.0.26090 |
| **M** | Recording of A running against the simulated scanner | `re/mitschneiden.sh` |

**Confidence.** *Code*: found in the vendor module. *Recording*: also observed while the vendor driver was running. *Assumed*: not
confirmed, to be checked on a device. The simulator is built from the same findings, so a recording proves what the vendor driver sends, not
how the real device replies.

Multi-byte values are big endian, offsets are hexadecimal.

## Device
USB `0a38:0163`, class 255, bulk IN `0x81`, bulk OUT `0x02`, interrupt IN `0x83` (8 bytes). Source: descriptor posted to the sane-devel mailing list
(06/2024); the ID is also in `IRIScanPro5.inf`. The ID of the "Pro 5 File" variant is unknown.

## Transport (I/A `CUsbIO::DoIo`, M)
1. Command: 12 bytes via control OUT, `bmRequestType 0x40`, `bRequest 4`, `wValue = wIndex = 0`.
2. Data via bulk IN or OUT, if the command has any.
3. Status: 3 bytes via bulk IN: control ID (2), result (1). `0` = good, `2` = fetch the condition with `E3`.

**Control ID.** Bytes 1–2 of every command, of the status and of most data replies. The application passes it to `AVInitializeDriver`: IRIS uses
`2200`, Avision `EAA9` (code). The backend uses `2200` and falls back to `EAA9`. That the Pro 5 answers to `2200` is inferred from the IRIS
application and unchecked.

## Commands
| Byte 0 | Purpose | Parameters |
|---|---|---|
| `E2` | Inquiry | length in 9–a; first 5 bytes, then the length from reply bytes 3–4 |
| `E3` | Request sense | byte a = `2C` |
| `E4` | Set window | length in 8–a = `60` |
| `E6` | Reserve | byte b: `02` begin job, `00` feed sheet |
| `E7` | Release | byte b: `00` end sheet, `02` end job |
| `E8` | Paper in feeder? | byte a = `05`; reply byte 4 bit 0 |
| `A8` | Read data | type in 3–4, length in 7–a |
| `AA` | Send data | same as `A8` |

| Type | Direction | Content |
|---|---|---|
| `00` | read | image data, `40000` bytes at a time, without a leading control ID |
| `60` | read | calibration info, `24` bytes; byte 8 = `03`: no calibration needed |
| `61`/`82` | read/send | white calibration: raw data / correction values |
| `69` | read | NVRAM (counters); read by Avision's program, not by this backend |
| `81` | send | gamma table per channel: `00 00 01 01 08 00 <channel> 08` + 256 bytes |
| `8B` | send | `00 00 01 84` + quantisation luma (64) + chroma (64), in **row order**, not zigzag |
| `A0` | read | readiness; byte 4 = `01` ready |
| `A1` | read | button, `14` bytes |
| `B2` | read | duplex transfer mode in byte 4 (duplex only) |

**Not implemented on purpose:** writing NVRAM, firmware updates, changing the button display.

## Sequence (M)
```
E2(5) E2(full)                                       on open
E8  E6(02)  A8/A0  E4  [A8/B2 for duplex]  AA/8B  A8/60  AA/81 ×3
E6(00)  A8/00 … until end of page  E7(00)  E8        first sheet
E4  AA/81 ×3  A8/60  E6(00)  A8/00 …  E7(00)  E8     each further sheet
E7(02)                                               end
```
After a jam, `E7(00)` and `E7(02)` follow.

## Conditions (`E3`, `2C` bytes; I/A `ProcessSense`)
| Offset | Content |
|---|---|
| 4, 5, 7–8 | type, key (lower 4 bits), code |
| 9–c | valid bytes in the last block |
| 13, 17, 1b | width, lines, bytes of the page (32 bits each) |
| 1f | JPEG restart interval (16 bits, may be 0) |
| 21 | bytes per line |

`8001`/`8009` jam, `8002` cover open, `8003` no paper, `8004` end of page, `8005` double feed, `8016` end of page with double feed, `801c` skew,
`8022` front side finished, `8026` end of stack. Key `b` = cancelled at the device.

## Window (`E4`, `60` bytes; I/A `GetWindowDescriptor`, M)
| Offset | Content | Value |
|---|---|---|
| 0, 2, 3, 5 | control ID, version, length, unit | `2200`, `02`, `0060`, 300 |
| 7, b, f, 13 | left, top, width, length in 1/300 inch | 0, 0, full width, full length |
| 17, 19 | resolution x, y | |
| 1b, 1f, 23 | pixels, lines, bytes per line | |
| 27 | image type | `80` JPEG colour, `10` gray, `40` raw colour |
| 2b | sides | 1 front, 4 duplex, 5 back |
| 2d, 2e, 2f | compression, type, level | `03`, `02` colour / `04` gray, `84` |
| 32, 33 | contrast, brightness | `80` neutral |
| 35, 36, 38 | highlight, shadow, threshold | `ff`, `00`, `80` |
| 3b, 3e, 3f | background lines, switches, feeder | `01`, `10` = detect double feeds, `05` |

The vendor driver always requests the full area and crops on the host; black/white is fetched as gray JPEG. The backend does the same. Device
resolution: 300×200 up to 200 dpi, 300×300 up to 300 dpi, 600×600 above.

*Long pages*: the backend only sets a larger length. Whether the device needs more (the inquiry refers to a table at `30`) is an **assumption**.

## Image data
JPEG entropy data **without a header**, standard Huffman tables, YCbCr colour with 2×1 subsampling (code, `JDT` class). Size and restart interval are
only known from the condition at the end of the page, so the page is collected first and decoded afterwards.

If the device reports no size, the end of the data counts as the end of the paper. Damaged data inside the requested area is an error.
**Limit:** if the device uses no restart markers (interval 0), libjpeg cannot detect all damage.

Order in duplex mode, reply to `B2`, byte 4 (code): `0`/`7` blocks alternate front/back; `4`–`6` whole front first, then whole back; `1`–`3` interleaved
by line (not implemented, reported clearly). Which mode the Pro 5 reports is unknown; the vendor module defaults to 7.

## Inquiry, version 2 (I `Inquiry2ToScannerDeviceAbility200`)
`08`/`0a`/`0c` offsets of vendor/model/firmware; `18`/`1b` maximum width/length (24 bits, 1/300 inch); `28`/`2a` minimum; `33`–`35` image types;
`36` device type; `38` sides; `3a` optical resolution; `4c` buttons; `4d` ultrasonic sensors; `59` bit 0 double feed detection; `7d` bit 5 buttons
via `A1` instead of interrupt.

## Buttons (I `_AVReadPushButton`)
Both ways return the same structure (for `A1` from byte 4 on): state (1), button index (5), function number (1). The codes of the individual buttons
are **unknown**; `iriscan-buttons --show` prints them.

## Calibration
If the device asks for a white calibration (`A8/60` byte 8 ≠ 3), the vendor driver reads raw data, averages each pixel without the brightest third and sends
correction values. It apparently writes the header of that transfer incorrectly (values overlap), so the right format cannot be determined without a
device. The backend therefore sends nothing and prints a notice.
