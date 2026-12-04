# TEF668X Headless – korrigierte Firmware-Quellen

## Zielhardware

- TEF668X Headless USB Tuner
- STM32F072CBTx
- Arduino STM32 Core `3.1.0`
- Boardprofil `STMicroelectronics:stm32:GenF0:pnum=GENERIC_F072CBTX`
- TEF6687 / V205 mit 55.46667-MHz-Referenztakt

## Hauptursache: I²C-Pins waren falsch

Die generische STM32F072-Variante verwendet standardmäßig PB7 als SDA und PB6 als SCL. Das ist bei der Headless-Platine nicht die Verdrahtung des Tuners. Der Headless-Schaltplan führt:

- `PB8` → `SCL`
- `PB9` → `SDA`
- `PB7` → `RDS` / DAVN
- `PB6` → Antennen-Steuerleitung

Die Firmware initialisierte bisher `Wire.begin()` ohne Pin-Angaben und verwendete damit die generischen Standardpins PB7/PB6. Die TEF6687-I²C-Kommunikation lief somit nicht über die tatsächlich angeschlossenen Pins.

Die korrigierte Konfiguration setzt `TUNER_I2C_SDA PB9` und `TUNER_I2C_SCL PB8`; der STM32-Wire-Treiber wird explizit mit `Wire.setSDA(PB9)`, `Wire.setSCL(PB8)` und anschließend `Wire.begin()` initialisiert. Die Antennensteuerung auf PB6 und der RDS-DAVN-Eingang auf PB7 bleiben dadurch getrennt vom I²C-Bus.

Referenzen:

- [Headless-Schaltplan](https://github.com/FMDX-org/tef668x-headless-usb-tuner/blob/d2341573968ae8b2638f9ec46c055f3c74108e0e/Kicad/TEF6687.kicad_sch)
- [STM32F072-Variante, Core 3.1.0](https://github.com/stm32duino/Arduino_Core_STM32/blob/3.1.0/variants/STM32F0xx/F072C8(T-U)_F072CB(T-U-Y)/variant_generic.h)
- [STM32F072-I²C-Pinmap, Core 3.1.0](https://github.com/stm32duino/Arduino_Core_STM32/blob/3.1.0/variants/STM32F0xx/F072C8(T-U)_F072CB(T-U-Y)/PeripheralPins.c)

## Weitere korrigierte Fehler

1. **I²C-Lesefehler wurden als gültige Daten interpretiert.** `Wire.read()` liefert bei leerem Empfang `-1`. Das wurde zuvor ohne Prüfung nach `uint8_t` umgewandelt (`255`). Die neue Implementierung prüft empfangene Byteanzahl und Übertragungsstatus, initialisiert Ausgabedaten und meldet fehlgeschlagene Lese- und Schreibvorgänge.
2. **Ungültiger Status `0xFFFF` konnte als aktiver Tuner gelten.** Die Startprüfung akzeptiert nun nur noch definierte Zustände (`STATE_ACTIVE`, `STATE_ACTIVE_FM`, `STATE_ACTIVE_AM`) und bricht bei I²C-Fehlern ab.
3. **I²C-Fehler bei der Abstimmung wurden nicht zurückgemeldet.** TEF668X-Schreiboperationen liefern jetzt ihren Übertragungsstatus zurück. Die Frequenz wird nur als erfolgreich gesetzt gemeldet, wenn die I²C-Übertragung erfolgreich war.
4. **Überflüssiger STOP nach `Wire.requestFrom(..., true)`.** Die STM32-Wire-Implementierung beendet diesen Lesevorgang bereits selbst. `busStop()` löst danach keinen zusätzlichen leeren Schreibvorgang aus.
5. **Startsequenz wartete nach einem fehlgeschlagenen Tunerstart erneut auf `x`.** Der Host sendet `x` nur einmal. Die Firmware wartet jetzt einmal auf `x` und wiederholt anschließend die Tuner-Initialisierung.
6. **USB-CDC-Puffer konnten ungelesene bzw. ungesendete Bytes überschreiben.** Die Ringpuffer wurden vergrößert und prüfen vor dem Schreiben auf freien Platz.
7. **USB-CDC-`flush()` löschte den RX-Eingangspuffer.** `Dispatcher::hello()` verwirft eingetroffene Host-Kommandos nicht mehr beim Senden der Startmeldung.
8. **Modus-Callback verwendete Frequenz statt Schrittweite als vorherigen Schritt.** Der Zugriff auf `getStep()` ist korrigiert.
9. **Weitere TEF-Kommandos prüfen nun I²C-Übertragungsfehler**, statt ungeachtet eines NACK Erfolg zu melden.

## Referenztakt und Patch

Die Konfiguration bleibt auf `55466670` Hz und aktiviert den V205-Patch. Laut Hardware-README des Headless-Projekts unterstützt nur V205 den 55.46667-MHz-Quarz. Die Firmware bricht den Start daher ab, wenn die erkannte Version nicht V205 ist, statt mit einer ungeeigneten Referenztaktkonfiguration weiterzulaufen.

## Kompilieren auf dem Linux-Mint-Server

Die Firmware wird absichtlich nicht automatisch geflasht. Das Build-Skript nutzt genau das Boardprofil und den STM32-Core aus dem bisherigen Build und erzeugt eine getrennte Ausgabedatei.

Im entpackten Projektverzeichnis ausführen:

```bash
./build-fixed.sh
```

Voraussetzungen:

- `arduino-cli`
- `STMicroelectronics:stm32` in Version `3.1.0`
- TinyUSB-Arduino-Bibliothek, wie beim bisherigen Headless-Build

Bei erfolgreichem Build wird die Datei erstellt:

```text
~/FM-DX-Tuner-TEF668X-Headless.bin
```

Das Skript zeigt Dateigröße und SHA256-Prüfsumme an. Es führt **keinen Flashvorgang** aus. Erst nach erfolgreicher Kompilierung sollte diese neue Datei mit dem bisherigen DFU-Verfahren aufgespielt werden.

## Sicherung

Die ursprüngliche Flash-Sicherung `TEF6687_original_flash.bin` ist nicht Bestandteil dieses Pakets und wurde nicht verändert. Ihre beim Prüfen ermittelte SHA256-Prüfsumme lautet `b7fcd02f2d0e57247a6c92ea52e9918200be723967a76d95805991ccc806d51e`. Die alte Firmwaredatei aus dem vorherigen Build ist ebenfalls nicht als neue Firmware beigelegt.

## Prüfstatus

Die geänderten I²C- und TEF668X-C++-Dateien wurden in einer lokalen Syntaxprüfung mit C++17 und Arduino/Wire-API-Stubs geprüft. Das ist **kein Ersatz** für den echten Arduino-STM32-Build. Dieser muss mit dem oben genannten Skript auf dem Linux-Mint-Server erfolgen, weil hier keine Arduino CLI und kein STM32-Compiler installiert sind.
