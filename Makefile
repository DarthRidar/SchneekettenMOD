# Schneeketten MOD - Offline-Mod-Garage fuer SnowRunner auf der PS5
#   export PS5_PAYLOAD_SDK=/opt/ps5-payload-sdk
#   make          -> srmodd.elf
#   make deploy   -> per FTP in den Payload Manager kopieren (/data/pldmgr/payloads/SchneekettenMOD/)
#   make test     -> direkt an den ELF-Loader senden (Port 9021)
#   make host     -> Testversion fuer Linux:
#                    SRMOD_BASE=/tmp/sr SRMOD_SANDBOX=/tmp/sb SRMOD_USB=/tmp/usb ./srmodd.host

PS5_HOST ?= 10.67.33.119
PS5_PORT ?= 9021
FTP_PORT ?= 2121
DEPLOY_DIR ?= /data/pldmgr/payloads/SchneekettenMOD

ELF := srmodd.elf
VERSION := $(shell cat VERSION)
CFLAGS := -Wall -O2 -DPS5_BUILD -DVERSION=\"$(VERSION)\"

ifeq ($(filter host clean,$(MAKECMDGOALS)),)
  ifdef PS5_PAYLOAD_SDK
    include $(PS5_PAYLOAD_SDK)/toolchain/prospero.mk
  else
    $(error PS5_PAYLOAD_SDK ist nicht gesetzt)
  endif
endif

all: $(ELF)

$(ELF): main.c ui.h VERSION
	$(CC) $(CFLAGS) -o $@ main.c -lpthread

# Kopiert die Payload samt Beschreibung in den Ordner des Payload Managers
# (ftpsrv muss auf der PS5 laufen, Port $(FTP_PORT)).
deploy: $(ELF)
	python3 mkjson.py $(ELF) SchneekettenMOD.elf.json
	curl -sS --ftp-create-dirs -T $(ELF) "ftp://$(PS5_HOST):$(FTP_PORT)$(DEPLOY_DIR)/SchneekettenMOD.elf"
	curl -sS -T SchneekettenMOD.elf.json "ftp://$(PS5_HOST):$(FTP_PORT)$(DEPLOY_DIR)/SchneekettenMOD.elf.json"
	@echo "  -> $(DEPLOY_DIR)/"

test: $(ELF)
	socat -t 2 FILE:$(ELF) TCP:$(PS5_HOST):$(PS5_PORT)

host: main.c ui.h VERSION
	cc -Wall -O2 -DVERSION=\"$(VERSION)\" -o srmodd.host main.c -lpthread

# ui.h wird aus ui.html erzeugt
ui.h: ui.html
	python3 mkui.py

clean:
	rm -f $(ELF) srmodd.host SchneekettenMOD.elf.json
