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
- Eigene Kachel im **Medien-Tab** der PS5 (Web-Verknüpfung, Title-ID `SKMD00001`), bedienbar am Fernseher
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

## Kachel im Medien-Tab

Die Kachel ist eine Web-Verknüpfung (`param.json` mit `deeplinkUri`), die den PS5-Browser auf
`http://127.0.0.1:9478/` öffnet. Sie wird als kleines PKG installiert (getestet auf Firmware 13.60):

```sh
git clone https://github.com/kvnhrt/ps5-browser-app && cd ps5-browser-app
cp ../Schneeketten_Mod/tile/param.json ../Schneeketten_Mod/tile/icon0.png assets/
make pkg        # braucht das .NET SDK
```

Das PKG aus `build/` wie gewohnt installieren. Die Kachel zeigt nur etwas an, wenn der Dienst läuft.

## Status

Früher Stand. Mod-Import, Preisanpassung und Installation sind unter Linux getestet;
Der Kill-Switch ist auf der PS5 noch nicht verlässlich getestet.

Die Offline-Methode basiert auf der PS4-Anleitung von lzdx.
Kein offizielles Produkt; „SnowRunner“ ist eine Marke der jeweiligen Rechteinhaber.
