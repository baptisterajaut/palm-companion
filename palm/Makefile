# Palm side of Palm Companion.
#   make        -> build/companion-en.prc and build/companion-fr.prc (prc-tools-remix + PilRC, SDK picked by
#                  palmdev-prep)
#   make test   -> host unit tests on core/, plus a 68k compile check of core/
#   make push TREO=<bdaddr>  -> install the French build over Bluetooth OBEX push (LOCALE=en for the English one;
#                               press Disconnect/Déconnecter on the Palm first: the running engine keeps the app
#                               database protected, so the push cannot replace it)
#   make selftest -> build/selftest.prc: the protocol vectors run on the Palm itself
#   make fake     -> build/companion-fake-en.prc and build/companion-fake-fr.prc: the app with a canned phone, for
#                    the emulator
#   make clean
#
# One PRC per language, same database name and creator: installing one replaces the other. English is the source
# text; French comes from -DLOCALE_FR (TR in src/app.h) and pilrc -L FRENCH (TRANSLATION in src/companion.rcp).
# The rules below build the language in LOCALE, in its own build/<lang>/ so objects never mix languages; all and
# fake run them once per language.

APP      = companion
NAME     = Palm Companion
CREATOR  = PaPa

CC       = m68k-palmos-gcc
# PalmOne (Treo) SDK: its headers include each other as <Common/System/...> and <68K/System/...> while the
# directories are lowercase, so build/inc maps those names with symlinks.
PALMONE  = /opt/palmdev/PalmOne/Incs
CFLAGS   = -O2 -Wall -I$(BUILD)/inc -I$(PALMONE)/68k/system -I$(PALMONE)/common/system \
           -I$(PALMONE)/68k/libraries/toneslibrary -I$(PALMONE)/common/libraries/toneslibrary
HOSTCC   = cc
HOSTFLAGS = -std=c89 -pedantic -Wall -Wextra -Werror -Icore -Itest

BUILD    = build
LOCALES  = en fr
LOCALE   = fr
LDIR     = $(BUILD)/$(LOCALE)
DEFS_fr  = -DLOCALE_FR
PILRC_fr = -L FRENCH
SRCS     = $(wildcard src/*.c) $(wildcard core/*.c)
OBJS     = $(patsubst %.c,$(LDIR)/%.o,$(SRCS))
CORE     = $(wildcard core/*.c)
TESTS    = $(wildcard test/test_*.c)

all:
	for l in $(LOCALES); do $(MAKE) LOCALE=$$l prc || exit 1; done

prc: $(BUILD)/$(APP)-$(LOCALE).prc

$(BUILD)/inc/Common/System $(BUILD)/inc/68K/System:
	@mkdir -p $(dir $@)
	ln -sfn $(PALMONE)/$(if $(findstring 68K,$@),68k,common)/system $@

$(LDIR)/%.o: %.c $(wildcard src/*.h core/*.h) | $(BUILD)/inc/Common/System $(BUILD)/inc/68K/System
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(DEFS_$(LOCALE)) -Isrc -Icore -c $< -o $@

# Code that runs from system callbacks once the app has exited must not touch globals (src/engine.h).
ENGINE_OBJS = $(LDIR)/src/engine.o $(LDIR)/src/link.o $(LDIR)/src/store.o $(LDIR)/core/session.o \
              $(LDIR)/core/proto.o

$(LDIR)/$(APP): $(OBJS)
	sh tools/a5check.sh $(ENGINE_OBJS)
	$(CC) $(CFLAGS) $^ -o $@

# PilRC writes one .bin per resource; a stamp file tracks them as a group.
$(LDIR)/res.stamp: src/$(APP).rcp src/resource.h $(wildcard res/*.ppm)
	@mkdir -p $(LDIR)/res
	rm -f $(LDIR)/res/*.bin
	pilrc -q $(PILRC_$(LOCALE)) -I src src/$(APP).rcp $(LDIR)/res
	touch $@

$(BUILD)/$(APP)-$(LOCALE).prc: $(LDIR)/$(APP) $(LDIR)/res.stamp
	build-prc $@ "$(NAME)" $(CREATOR) $(LDIR)/$(APP) $(LDIR)/res/*.bin

test: $(BUILD)/host-tests
	./$(BUILD)/host-tests ../protocol/vectors.txt
ifneq ($(CORE),)
	$(CC) $(CFLAGS) -Icore -fsyntax-only $(CORE)
endif

$(BUILD)/host-tests: $(TESTS) $(CORE) $(wildcard test/*.h core/*.h)
	@mkdir -p $(BUILD)
	$(HOSTCC) $(HOSTFLAGS) $(TESTS) $(CORE) -o $@

# Install on the device over Bluetooth OBEX push: make push TREO=<bdaddr> [LOCALE=en]
push: $(BUILD)/$(APP)-$(LOCALE).prc
	@test -n "$(TREO)" || { echo "usage: make push TREO=<bdaddr> [LOCALE=en]"; exit 1; }
	python3 -I tools/obex_push.py $(TREO) $< || { echo "push failed: is the Palm awake, and Palm Companion disconnected (Disconnect / Déconnecter)?"; exit 1; }

# On-device self-test: same vectors, real 68k runtime. No UI text: LOCALE's objects do.
$(BUILD)/selftest: $(LDIR)/test/palm_selftest.o $(LDIR)/core/proto.o
	$(CC) $(CFLAGS) $^ -o $@

$(BUILD)/selftest-res.stamp: test/selftest.rcp ../protocol/vectors.txt
	@mkdir -p $(BUILD)/selftest-res
	rm -f $(BUILD)/selftest-res/*.bin
	pilrc -q test/selftest.rcp $(BUILD)/selftest-res
	touch $@

$(BUILD)/selftest.prc: $(BUILD)/selftest $(BUILD)/selftest-res.stamp
	build-prc $@ "PC Selftest" PaPt $(BUILD)/selftest $(BUILD)/selftest-res/*.bin

selftest: $(BUILD)/selftest.prc

# Emulator build: test/fake_link.c replays a phone session in place of Bluetooth.
FAKE_OBJS = $(filter-out $(LDIR)/src/link.o,$(OBJS)) $(LDIR)/test/fake_link.o

$(LDIR)/companion-fake: $(FAKE_OBJS)
	$(CC) $(CFLAGS) $^ -o $@

$(BUILD)/companion-fake-$(LOCALE).prc: $(LDIR)/companion-fake $(LDIR)/res.stamp
	build-prc $@ "$(NAME)" $(CREATOR) $(LDIR)/companion-fake $(LDIR)/res/*.bin

fake:
	for l in $(LOCALES); do $(MAKE) LOCALE=$$l $(BUILD)/companion-fake-$$l.prc || exit 1; done

clean:
	rm -rf $(BUILD)

.PHONY: all prc test push selftest fake clean
