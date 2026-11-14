# Schneeketten MOD - Offline-Mod-Garage fuer SnowRunner auf der PS5
#   export PS5_PAYLOAD_SDK=/opt/ps5-payload-sdk
#   make          -> srmodd.elf + fertiger Ordner dist/SchneekettenMOD/
#   make deploy   -> per FTP nach /data/homebrew/SchneekettenMOD/ kopieren
#   make test     -> direkt an den ELF-Loader senden (Port 9021)
#   make host     -> Testversion fuer Linux:
#                    SRMOD_BASE=/tmp/sr SRMOD_SANDBOX=/tmp/sb SRMOD_USB=/tmp/usb ./srmodd.host

PS5_HOST ?= 10.67.33.119
PS5_PORT ?= 9021
FTP_PORT ?= 2121

ELF := srmodd.elf
CFLAGS := -Wall -O2 -DPS5_BUILD

ifeq ($(filter host clean,$(MAKECMDGOALS)),)
  ifdef PS5_PAYLOAD_SDK
    include $(PS5_PAYLOAD_SDK)/toolchain/prospero.mk
  else
    $(error PS5_PAYLOAD_SDK ist nicht gesetzt)
  endif
endif

all: dist

$(ELF): main.c ui.h
	$(CC) $(CFLAGS) -o $@ main.c -lpthread

dist: $(ELF)
	rm -rf dist && mkdir -p dist
	cp -r homebrew/SchneekettenMOD dist/
	cp $(ELF) dist/SchneekettenMOD/eboot.elf

deploy: dist
	@echo "Hinweis: ftpsrv muss auf der PS5 laufen (FTP-Port $(FTP_PORT))."
	cd dist && find SchneekettenMOD -type f | while read f; do \
	  curl -sS --ftp-create-dirs -T "$$f" "ftp://$(PS5_HOST):$(FTP_PORT)/data/homebrew/$$f" && echo "  -> $$f"; done

test: $(ELF)
	socat -t 2 FILE:$(ELF) TCP:$(PS5_HOST):$(PS5_PORT)

host: main.c ui.h
	cc -Wall -O2 -o srmodd.host main.c -lpthread

# ui.h wird aus ui.html erzeugt (nur noetig, wenn du ui.html aenderst)
ui.h: ui.html
	python3 mkui.py

clean:
	rm -rf $(ELF) srmodd.host dist
