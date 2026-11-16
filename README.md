# Schneeketten MOD

Offline-Mod-Garage für **SnowRunner** auf einer gejailbreakten **PS5** (PPSA04930).
Ein Hintergrunddienst (`srmodd`, Payload für das [ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk))
mit eingebauter Weboberfläche auf Port **9478**.

![Logo](tile/icon0.png)

## Was es macht

- Importiert mod.io-ZIPs vom USB-Stick (`/` oder `srmod/`), aus `/data/srmod/inbox` oder per Browser-Upload
- Legt die Mods in der Garage ab (`/data/srmod/mods/<Mod-ID>/`)
- Installiert sie beim Start von SnowRunner in `download0/Mods/.modio/` (inkl. `info.json` und `userprofile`)
- Preise pro Mod: Original, kostenlos, Prozent oder Festpreis
- Warnt bei Mods ohne PS5-Texturen (`playstation_5.pak`) – die erscheinen im Spiel schwarz
- Android-App (`android/`), die die Oberfläche am Handy öffnet
- Update-Hinweis in der Oberfläche (vergleicht mit der Datei `VERSION` in diesem Repository)
- Experimenteller Kill-Switch (Standard: aus)

Der Mod-Browser im Spiel bleibt nur offen, wenn die PS5 **kein Netzwerk** hat (LAN-Kabel ziehen).

## Bauen

```sh
export PS5_PAYLOAD_SDK=/opt/ps5-payload-sdk
make            # srmodd.elf
make deploy     # per FTP in den Payload Manager (/data/pldmgr/payloads/SchneekettenMOD/, ftpsrv Port 2121)
make test       # direkt an den ELF-Loader (Port 9021)
make host       # Testversion für Linux
```

Oberfläche: `http://<PS5-IP>:9478/`

## Android-App

Im Ordner `android/` liegt eine kleine App, die die Oberfläche auf dem Handy öffnet
(WebView auf `http://<PS5-IP>:9478/`). Beim ersten Start fragt sie die IP der PS5 ab;
Mod-ZIPs lassen sich direkt vom Telefon hochladen.

Die APK wird von GitHub Actions gebaut (`.github/workflows/android.yml`): nach jedem Push
liegt sie im **Actions**-Tab unter dem letzten Lauf → *Artifacts* (`SchneekettenMOD-apk`).
Ein Tag `v*` hängt die APK zusätzlich an ein Release.

## PS5-Menükachel

Bewusst nicht enthalten. Auf FW 13.60 ließ sich keine zuverlässige Selbst-Installation finden,
ohne den Start der Payload zu gefährden. Die Oberfläche läuft über Browser oder die Android-App.

## Status