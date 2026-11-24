# System-Widget (POCO X7 Pro)

Transparentes Homescreen-Widget mit **weißer Schrift**:

- **Temperaturen:** Akku, CPU, GPU, Gehäuse und – soweit das Gerät sie liefert – Modem, NPU, Ladechip, Display usw. (bis zu 8 Zeilen)
- **Auslastung:** CPU, GPU, RAM (mit Balken, GB-Angabe und Swap)
- **Akku-Zeile:** Ladestand, Laden/Entladen, Strom in mA, Spannung

Die Aktualisierung läuft alle 1/2/5 s, solange der Bildschirm an ist (im Standby wird nichts gemessen).

## Installieren

1. APK aus GitHub Actions (Artifact `SystemWidget-apk`) oder dem Release laden und installieren.
2. App **System-Widget** einmal öffnen, Benachrichtigungen erlauben, Akku-Optimierung ausschalten.
3. Homescreen lange drücken → Widgets → **System-Widget**.

## Werte ohne Root freischalten (einmalig, wichtig)

Android sperrt Apps den Zugriff auf `/proc/stat` und die meisten Thermal-Sensoren. Mit einem einmaligen ADB-Befehl
(USB-Debugging an, Handy per Kabel am PC) darf die App stattdessen `dumpsys` lesen:

```sh
adb shell pm grant de.darthridar.systemwidget android.permission.DUMP
```

Danach liefert `dumpsys thermalservice` CPU-/GPU-/Gehäuse-Temperaturen und `dumpsys cpuinfo` die CPU-Last.
Die App zeigt unter **Diagnose**, welche Werte auf deinem Gerät tatsächlich ankommen.

## Grenzen

- **GPU-Last:** Der POCO X7 Pro hat eine Mali-GPU (Dimensity 8400-Ultra). Die Last-Datei ist ohne Root meist gesperrt – dann zeigt das Widget „–“. Mit Root (Haken in der App) wird sie per `su` gelesen.
- **Akkutemperatur** und **RAM** funktionieren immer ohne Zusatzrechte.
- Welche Sensornamen es gibt, ist Sache von Xiaomi/MediaTek; unbekannte Sensoren erscheinen mit ihrem Rohnamen (die heißesten zuerst).

## HyperOS

Damit der Dienst nicht beendet wird: Einstellungen → Apps → System-Widget → **Autostart** an, Energiesparmodus **Keine Einschränkungen**, App in der Übersicht festhalten (Schloss-Symbol).
