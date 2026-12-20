# Timewave Zero tools
#
#   make                 build everything
#   make test            build and run the regression tests
#   make NATIVE=1        tune for this machine's CPU (-march=native)
#   make install PREFIX=/usr/local
#   make clean
#
# Works with gcc and clang on Linux, macOS (Intel and Apple Silicon) and
# other POSIX systems.

CC      ?= cc
CFLAGS  ?= -O3
CFLAGS  += -std=gnu11 -Wall -Wextra -pedantic
LDLIBS  += -lm -lpthread
PREFIX  ?= /usr/local
BINDIR  ?= $(PREFIX)/bin

ifeq ($(NATIVE),1)
CFLAGS  += -march=native
endif

PROGS = twz-point twz-generator twz-generator-threaded datapoints-watkins
DATA  = DATA/DATA.TW1 DATA/DATA.TW2 DATA/DATA.TW3 DATA/DATA.TW4

all: $(PROGS)

twz.o: twz.c twz.h $(DATA)
	$(CC) $(CFLAGS) -c -o $@ twz.c

twz-point: twz-point.c twz.o twz.h
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ twz-point.c twz.o $(LDLIBS)

twz-generator: twz-generator.c twz.o twz.h
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ twz-generator.c twz.o $(LDLIBS)

twz-generator-threaded: twz-generator.c twz.o twz.h
	$(CC) $(CFLAGS) -DTWZ_THREADED $(LDFLAGS) -o $@ twz-generator.c twz.o $(LDLIBS)

datapoints-watkins: datapoints-watkins.c twz.o twz.h
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ datapoints-watkins.c twz.o $(LDLIBS)

test: all
	@sh tests/run-tests.sh

docs:
	doxygen twz.doxyfile

install: all
	install -d $(DESTDIR)$(BINDIR)
	install -m 755 $(PROGS) $(DESTDIR)$(BINDIR)

uninstall:
	cd $(DESTDIR)$(BINDIR) && rm -f $(PROGS)

clean:
	rm -f *.o $(PROGS)

.PHONY: all test docs install uninstall clean
