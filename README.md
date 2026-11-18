# SchneekettenMOD  `BETA`

> **Beta-Software.** In Entwicklung, kann Fehler enthalten. Nutzung auf eigene Gefahr.

Offline-Mod-Garage für **SnowRunner** auf einer gejailbreakten **PS5** (PPSA04930).
Ein Hintergrunddienst (Payload für das [ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk))
mit eingebauter Weboberfläche auf Port **9478**.

![Logo](tile/icon0.png)

## Was es macht

- Importiert mod.io-ZIPs vom USB-Stick (`/` oder `SchneekettenMOD/`), aus `/data/SchneekettenMOD/inbox` oder per Browser-Upload
- Legt die Mods in der Garage ab (`/data/SchneekettenMOD/mods/<Mod-ID>/`)
- Installiert sie beim Start von SnowRunner in `download0/Mods/.modio/` (inkl. `info.json` und `userprofile`)
- Preise pro Mod: Original, kostenlos, Prozent oder Festpreis
- Warnt bei Mods ohne PS5-Texturen (`playstation_5.pak`) – die erscheinen im Spiel schwarz
- Android-App (`android/`), die die Oberfläche am Handy öffnet
- Update-Hinweis in der Oberfläche (vergleicht mit der Datei `VERSION` in diesem Repository)
- **Update-Schutz** (Knopf in den Einstellungen, dauerhaft): sperrt per Reject-Host-Route nur die PS5-Firmware-Update-Server aus der Update-Blocklist (59 Hosts, keine Wildcards auf playstation.net/.com), auch ohne laufendes Spiel. Adressen werden alle 5 Minuten neu aufgelöst. Bleibt nach „Beenden“ bis zum Neustart der PS5 aktiv, nach AUS werden die Routen sofort entfernt; die Einstellung bleibt gespeichert und wird beim nächsten Start des Payloads automatisch wieder angewandt
- **Gezielte Sperre** („Nur mod.io gesperrt“, experimentell): sperrt nur die Server-Adressen aus `/data/SchneekettenMOD/blockhosts.txt` (fest: `api.mod.io`, `mod.io`; `blockhosts.txt` nimmt Zusätze, auch in der Schreibweise `||host^`) per Reject-Host-Route. Internet, Heimnetz und andere Payloads bleiben unberührt; die Adressen werden minütlich neu aufgelöst und nach dem Spiel wieder freigegeben. Eine echte Sperre nur für den Spielprozess ist ohne Kernel-Eingriff nicht möglich – diese Variante sperrt nach Zieladresse, nicht nach Prozess
- **mod.io durchsuchen**: Die Oberfläche fragt mod.io direkt aus dem Browser ab (eigener kostenloser API-Key, nur im Browser gespeichert), zeigt nur Mods mit PS5-Dateien und lädt sie per Knopfdruck in die Garage – ohne PSN und ohne Spiel
- Experimenteller Kill-Switch (Standard: aus): „Nur Internet aus“ (Standard-Route entfernen, Heimnetz bleibt erreichbar) oder „Netzwerk aus“ (Schnittstellen abschalten). Nach dem Spiel wird alles automatisch wiederhergestellt
- Läuft dauerhaft im Hintergrund, bis in der Oberfläche **Beenden** gedrückt wird (beim Beenden wird das Netzwerk wieder eingeschaltet)
- Protokoll des letzten Spielstarts in der Oberfläche (`/data/SchneekettenMOD/last-sync.txt`): pro Mod kopiert / übersprungen / Warnungen
- Diagnose: `/data/SchneekettenMOD/diag-tree.txt` zeigt den Mod-Ordner des Spiels, solange es läuft

Der Mod-Browser im Spiel bleibt nur offen, wenn die PS5 **kein Netzwerk** hat (LAN-Kabel ziehen).

## Bauen

```sh
export PS5_PAYLOAD_SDK=/opt/ps5-payload-sdk
make            # SchneekettenMOD_v<Version>.elf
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
- `SchneekettenMOD_PS5.pkg` – die Medien-Tab-Kachel (in der CI aus `tile/param.json`
  und `tile/icon0.png` mit dem Paketbauer von kvnhrt/ps5-browser-app erzeugt)

Alle drei werden vollständig von GitHub gebaut – du brauchst dafür weder das PS5-SDK
noch .NET lokal.

## PS5-Menükachel

Bewusst nicht enthalten. Auf FW 13.60 ließ sich keine zuverlässige Selbst-Installation finden,
ohne den Start der Payload zu gefährden. Die Oberfläche läuft über Browser oder die Android-App.

## Status