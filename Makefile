CC      ?= gcc
CFLAGS  ?= -std=c11 -O2 -Wall -Wextra -Wshadow -Wformat=2 -pipe
LDFLAGS ?= -pthread -lm

TARGET   = kimtop
SRCS     = src/main.c src/json.c src/metrics.c src/proc.c src/bridge.c src/ui.c src/input.c
OBJS     = $(SRCS:.c=.o)

PREFIX   ?= /usr/local
LIBEXEC  ?= $(PREFIX)/libexec
BINDIR   ?= $(PREFIX)/bin
DESTDIR  ?=

.PHONY: all clean install uninstall

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(CFLAGS) -o $@ $(OBJS) $(LDFLAGS)

src/%.o: src/%.c src/kimtop.h
	$(CC) $(CFLAGS) -c $< -o $@

install: $(TARGET)
	install -d $(DESTDIR)$(LIBEXEC) $(DESTDIR)$(BINDIR)
	install -m 755 $(TARGET) $(DESTDIR)$(LIBEXEC)/kimtop
	sed "s|@LIBEXEC@|$(LIBEXEC)|g" scripts/kimtop-wrapper.sh > $(DESTDIR)$(BINDIR)/kimtop
	chmod 755 $(DESTDIR)$(BINDIR)/kimtop
	@if [ -z "$(DESTDIR)" ] && [ -x /usr/bin/kimsystem ]; then ln -sf $(BINDIR)/kimtop /usr/bin/kimtop; fi

uninstall:
	rm -f $(DESTDIR)$(LIBEXEC)/kimtop $(DESTDIR)$(BINDIR)/kimtop
	@if [ -z "$(DESTDIR)" ] && [ -L /usr/bin/kimtop ]; then rm -f /usr/bin/kimtop; fi

clean:
	rm -f $(OBJS) $(TARGET)
