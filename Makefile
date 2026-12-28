# tiny: small Linux tools that each answer one question. Needs GNU make.
VERSION = 0.1.0
CC      ?= cc
STRIP   ?= strip
CFLAGS  ?= -Os
PREFIX  ?= /usr/local
DESTDIR ?=
BUILD   = build
LIMIT   = 16384

WARN  = -std=c11 -Wall -Wextra -Werror
# No unwind tables (C never needs them here) and no jump tables for library calls.
SMALL = -ffunction-sections -fdata-sections -fno-plt \
	-fno-asynchronous-unwind-tables -fno-unwind-tables
# RELRO makes one small table read-only after start, but it needs a hole of up to
# one page in the file, and arm64 pages count as 64 KB. These tools must fit in
# 16 KB, so it is left out. PIE, stack protector and the rest stay on.
LINK  = -Wl,--gc-sections -Wl,-z,noseparate-code -Wl,-z,now -Wl,-z,norelro \
	-Wl,--hash-style=gnu -Wl,--build-id=none
ifneq (,$(findstring aarch64,$(shell $(CC) -dumpmachine)))
# Without this the linker leaves up to 4 KB empty before the data.
LINK += -Wl,-z,common-page-size=65536
# The linker works around a fault of the Cortex-A53. The default way may add 4 KB,
# this one changes an instruction in place, which always fits in small programs.
LINK += -Wl,--fix-cortex-a53-843419=adr
# Shorter addresses, for programs below 1 MB.
SMALL += -mcmodel=tiny
endif
SAN   = -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all

C_TOOLS  = $(basename $(notdir $(wildcard src/*.c)))
SH_TOOLS = $(basename $(notdir $(wildcard src/*.sh)))
TOOLS    = $(sort $(C_TOOLS) $(SH_TOOLS))
BINS     = $(addprefix $(BUILD)/,$(TOOLS))
ASAN     = $(addprefix $(BUILD)/asan/,$(TOOLS))

all: $(BINS)

$(BUILD)/%: src/%.c src/tiny.h Makefile
	@mkdir -p $(@D)
	$(CC) $(WARN) $(CFLAGS) $(SMALL) -DVERSION='"$(VERSION)"' $(LDFLAGS) $(LINK) -o $@ $<
	$(STRIP) -R .comment $@
	@$(STRIP) --strip-section-headers $@ 2>/dev/null || true

$(BUILD)/%: src/%.sh Makefile
	@mkdir -p $(@D)
	sed 's/@VERSION@/$(VERSION)/' $< > $@
	chmod 755 $@

$(BUILD)/asan/%: src/%.c src/tiny.h Makefile
	@mkdir -p $(@D)
	$(CC) $(WARN) $(SAN) -DVERSION='"$(VERSION)"' -o $@ $<

$(BUILD)/asan/%: $(BUILD)/%
	@mkdir -p $(@D)
	cp $< $@

test: all
	sh tests/run.sh $(BUILD) $(TOOLS)

# The same tests again, with the memory and undefined behaviour checkers. Memory
# that is still in use when a tool exits is not counted as an error.
asan: $(ASAN)
	ASAN_OPTIONS=detect_leaks=0 sh tests/run.sh $(BUILD)/asan $(C_TOOLS)

size: all
	sh tests/size.sh $(LIMIT) $(addprefix $(BUILD)/,$(C_TOOLS))

install: all
	install -d $(DESTDIR)$(PREFIX)/bin $(DESTDIR)$(PREFIX)/share/man/man1
	for t in $(TOOLS); do \
	  install -m 755 $(BUILD)/$$t $(DESTDIR)$(PREFIX)/bin/ && \
	  install -m 644 man/$$t.1 $(DESTDIR)$(PREFIX)/share/man/man1/ || exit 1; done

uninstall:
	for t in $(TOOLS); do \
	  rm -f $(DESTDIR)$(PREFIX)/bin/$$t $(DESTDIR)$(PREFIX)/share/man/man1/$$t.1; done

clean:
	rm -rf $(BUILD)

.PHONY: all test asan size install uninstall clean
