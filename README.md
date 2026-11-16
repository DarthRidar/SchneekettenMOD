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

## Bauen über GitHub (Releases)

Der Workflow `.github/workflows/build.yml` baut bei jedem Push die `.elf` und die `.apk`;
sie liegen dann im **Actions**-Tab unter dem letzten Lauf → *Artifacts*.

Ein **Release mit allen Dateien zum bequemen Download** entsteht bei einem Versions-Tag:

```sh
git tag v0.8.0
git push --tags
```

Das Release enthält dann:
- `SchneekettenMOD_v0.8.0.elf` – die PS5-Payload (in der CI mit dem ps5-payload-sdk gebaut)
- `SchneekettenMOD.apk` – die Android-App
- `SchneekettenMOD-Kachel.pkg` – die Medien-Tab-Kachel, **nur wenn `tile/tile.pkg` im Repo liegt**

Damit das PKG mitkommt, einmalig deine gebaute Kachel ins Repo legen und mitcommitten:

```sh
cp /pfad/zu/deiner/kachel.pkg tile/tile.pkg
git add -f tile/tile.pkg
git commit -m "Kachel-PKG fuer Releases"
```

## PS5-Menükachel

Bewusst nicht enthalten. Auf FW 13.60 ließ sich keine zuverlässige Selbst-Installation finden,
ohne den Start der Payload zu gefährden. Die Oberfläche läuft über Browser oder die Android-App.

## Status