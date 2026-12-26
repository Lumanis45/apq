CFLAGS ?= -O2
CFLAGS += -Wall -Wextra -Wpedantic
LDLIBS += -ljansson -lalpm
PREFIX ?= /usr/local
BINDIR = $(DESTDIR)$(PREFIX)/bin
TARGET = build/apq

.PHONY: all test install uninstall reinstall clean

all: $(TARGET)

SRC = src/main.c src/aur.c src/git.c src/build.c src/scan.c
RULES_ID = $(shell sha256sum src/rules.h | cut -d' ' -f1)

$(TARGET): $(SRC) src/apq.h src/rules.h Makefile
	@mkdir -p build
	$(CC) $(CPPFLAGS) -DAPQ_RULES_ID='"$(RULES_ID)"' $(CFLAGS) -pthread $(SRC) $(LDFLAGS) $(LDLIBS) -o $@

test: $(TARGET)
	bash tests/test.sh "$(abspath $(TARGET))"

install: $(TARGET)
	install -Dm755 $(TARGET) "$(BINDIR)/apq"

uninstall:
	rm -f -- "$(BINDIR)/apq"

reinstall: install

clean:
	rm -f -- $(TARGET)
