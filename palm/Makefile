# Palm side of Palm Companion.
#   make        -> build/companion.prc (prc-tools-remix + PilRC, SDK picked by palmdev-prep)
#   make test   -> host unit tests on core/, plus a 68k compile check of core/
#   make push TREO=<bdaddr>  -> install over Bluetooth OBEX push (press Déconnecter on the Palm first: the running
#                               engine keeps the app database protected, so the push cannot replace it)
#   make selftest -> build/selftest.prc: the protocol vectors run on the Palm itself
#   make fake     -> build/companion-fake.prc: the app with a canned phone, for the emulator
#   make clean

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
SRCS     = $(wildcard src/*.c) $(wildcard core/*.c)
OBJS     = $(patsubst %.c,$(BUILD)/%.o,$(SRCS))
CORE     = $(wildcard core/*.c)
TESTS    = $(wildcard test/test_*.c)

all: $(BUILD)/$(APP).prc

$(BUILD)/inc/Common/System $(BUILD)/inc/68K/System:
	@mkdir -p $(dir $@)
	ln -sfn $(PALMONE)/$(if $(findstring 68K,$@),68k,common)/system $@

$(BUILD)/%.o: %.c $(wildcard src/*.h core/*.h) | $(BUILD)/inc/Common/System $(BUILD)/inc/68K/System
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Isrc -Icore -c $< -o $@

# Code that runs from system callbacks once the app has exited must not touch globals (src/engine.h).
ENGINE_OBJS = $(BUILD)/src/engine.o $(BUILD)/src/link.o $(BUILD)/src/store.o $(BUILD)/core/session.o \
              $(BUILD)/core/proto.o

$(BUILD)/$(APP): $(OBJS)
	sh tools/a5check.sh $(ENGINE_OBJS)
	$(CC) $(CFLAGS) $^ -o $@

# PilRC writes one .bin per resource; a stamp file tracks them as a group.
$(BUILD)/res.stamp: src/$(APP).rcp src/resource.h $(wildcard res/*.ppm)
	@mkdir -p $(BUILD)/res
	rm -f $(BUILD)/res/*.bin
	pilrc -q -I src src/$(APP).rcp $(BUILD)/res
	touch $@

$(BUILD)/$(APP).prc: $(BUILD)/$(APP) $(BUILD)/res.stamp
	build-prc $@ "$(NAME)" $(CREATOR) $(BUILD)/$(APP) $(BUILD)/res/*.bin

test: $(BUILD)/host-tests
	./$(BUILD)/host-tests ../protocol/vectors.txt
ifneq ($(CORE),)
	$(CC) $(CFLAGS) -Icore -fsyntax-only $(CORE)
endif

$(BUILD)/host-tests: $(TESTS) $(CORE) $(wildcard test/*.h core/*.h)
	@mkdir -p $(BUILD)
	$(HOSTCC) $(HOSTFLAGS) $(TESTS) $(CORE) -o $@

# Install on the device over Bluetooth OBEX push: make push TREO=<bdaddr>
push: $(BUILD)/$(APP).prc
	@test -n "$(TREO)" || { echo "usage: make push TREO=<bdaddr>"; exit 1; }
	python3 -I tools/obex_push.py $(TREO) $< || { echo "push failed: is the Palm awake, and Palm Companion disconnected (Déconnecter)?"; exit 1; }

# On-device self-test: same vectors, real 68k runtime.
$(BUILD)/selftest: $(BUILD)/test/palm_selftest.o $(BUILD)/core/proto.o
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
FAKE_OBJS = $(filter-out $(BUILD)/src/link.o,$(OBJS)) $(BUILD)/test/fake_link.o

$(BUILD)/companion-fake: $(FAKE_OBJS)
	$(CC) $(CFLAGS) $^ -o $@

$(BUILD)/companion-fake.prc: $(BUILD)/companion-fake $(BUILD)/res.stamp
	build-prc $@ "$(NAME)" $(CREATOR) $(BUILD)/companion-fake $(BUILD)/res/*.bin

fake: $(BUILD)/companion-fake.prc

clean:
	rm -rf $(BUILD)

.PHONY: all test push selftest fake clean

