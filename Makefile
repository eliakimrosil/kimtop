CC      ?= gcc
CFLAGS  ?= -std=c11 -O2 -Wall -Wextra -Wshadow -Wformat=2 -pipe
LDFLAGS ?= -pthread -lm

TARGET   = kimtop
SRCS     = src/main.c src/json.c src/metrics.c src/proc.c src/bridge.c src/ui.c src/input.c
OBJS     = $(SRCS:.c=.o)

PREFIX   ?= /usr/local
LIBEXEC  ?= $(PREFIX)/libexec
BINDIR   ?= $(PREFIX)/bin

.PHONY: all clean install uninstall

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(CFLAGS) -o $@ $(OBJS) $(LDFLAGS)

src/%.o: src/%.c src/kimtop.h
	$(CC) $(CFLAGS) -c $< -o $@

install: $(TARGET)
	install -d $(LIBEXEC) $(BINDIR)
	install -m 755 $(TARGET) $(LIBEXEC)/kimtop
	install -m 755 scripts/kimtop-wrapper.sh $(BINDIR)/kimtop
	@if [ -x /usr/bin/kimsystem ]; then ln -sf $(BINDIR)/kimtop /usr/bin/kimtop; fi

uninstall:
	rm -f $(LIBEXEC)/kimtop $(BINDIR)/kimtop
	@if [ -L /usr/bin/kimtop ]; then rm -f /usr/bin/kimtop; fi

clean:
	rm -f $(OBJS) $(TARGET)
