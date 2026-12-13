CFLAGS ?= -O2 -Wall -Wextra
VERSION := $(shell git describe --always --dirty 2>/dev/null || echo dev)
GTK = $(shell pkg-config --cflags --libs gtk4 x11)

all: car-launcher test_carplay

car-launcher: src/car-launcher.c src/carplay.c src/system.c src/carplay.h src/system.h
	$(CC) $(CFLAGS) -DVERSION='"$(VERSION)"' -Isrc $(filter %.c,$^) -o $@ $(GTK) -lm

test_carplay: src/carplay.c tests/test_carplay.c
	$(CC) $(CFLAGS) -Isrc $^ -o $@ -lm

test: test_carplay
	./test_carplay
	sh -n data/car-launcher-session
	python3 -I -c "import xml.dom.minidom,sys; xml.dom.minidom.parse('data/openbox.xml')"

# car-launcher_<version>_<arch>.deb: sudo apt install ./car-launcher_*.deb
deb: car-launcher
	packaging/build-deb.sh

clean:
	rm -f car-launcher test_carplay car-launcher_*.deb

.PHONY: all test deb clean
