CC ?= cc
CFLAGS ?= -O2
WARN = -std=c11 -Wall -Wextra -Wpedantic -Werror

all: evo-x3-fand

evo-x3-fand: main.c controller.h
	$(CC) $(CFLAGS) $(WARN) main.c -o $@ $(LDFLAGS)

test-fand: test.c main.c controller.h
	$(CC) $(CFLAGS) $(WARN) test.c -o $@ $(LDFLAGS)

test: test-fand evo-x3-fand
	./test-fand
	printf '50 1100 1200\n91 2750 2800\n' | ./evo-x3-fand --replay | grep -Eq '^1,91,2750,2800,[0-9]+,[0-9]+,4300$$'
	! echo '91 invalid' | ./evo-x3-fand --replay

clean:
	rm -f test-fand evo-x3-fand

# Stage with DESTDIR for packaging. Never start a service or install APU tools.
install: evo-x3-fand
	install -Dm755 evo-x3-fand $(DESTDIR)/usr/local/sbin/evo-x3-fand
	install -Dm755 ../evo-x3-fan-control $(DESTDIR)/usr/local/sbin/evo-x3-fan-control
	install -Dm755 ec-module $(DESTDIR)/usr/local/libexec/evo-x3-ec-module
	install -Dm644 evo-x3-fand.service $(DESTDIR)/etc/systemd/system/evo-x3-fand.service

.PHONY: test clean all install
