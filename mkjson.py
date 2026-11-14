#!/usr/bin/env python3
"""Erzeugt die Beschreibungsdatei fuer den Payload Manager (<datei>.elf.json)."""
import hashlib, json, sys, time
elf, out = sys.argv[1], sys.argv[2]
ver = open("VERSION").read().strip()
data = open(elf, "rb").read()
json.dump({
    "name": "Schneeketten MOD",
    "filename": "SchneekettenMOD.elf",
    "url": "https://github.com/DarthRidar/Schneeketten_Mod",
    "source": "local",
    "source_direct": "Local",
    "description": "Offline-Mod-Garage fuer SnowRunner (Oberflaeche: Medien-Tab oder Port 9478)",
    "last_update": time.strftime("%Y-%m-%d"),
    "version": "v" + ver,
    "checksum": hashlib.sha256(data).hexdigest(),
    "category": "Utilities & Tools",
    "downloaded_at": time.strftime("%Y-%m-%dT%H:%M:%S%z"),
    "install_source": "local",
    "install_source_detail": "make deploy",
    "source_name": "Local",
}, open(out, "w"), indent=2)
print("  v%s  sha256 %s" % (ver, hashlib.sha256(data).hexdigest()[:16]))
