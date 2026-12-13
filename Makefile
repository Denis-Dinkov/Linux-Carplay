CFLAGS ?= -O2 -Wall -Wextra
override CFLAGS += -D_GNU_SOURCE -Isrc

# Stability builds: SAN=1 AddressSanitizer + UBSan (glibc, e.g. Ubuntu); SAN=ub UBSan that traps without a
# runtime library (musl/Alpine, the head unit). Any hit stops the program at the faulty line.
ifeq ($(SAN),1)
override CFLAGS += -O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=undefined
endif
ifeq ($(SAN),ub)
override CFLAGS += -g -fsanitize=undefined -fsanitize-trap=undefined
endif
MEDIA = $(shell pkg-config --cflags --libs libavcodec libavutil libswscale libswresample alsa)
SSL = $(shell pkg-config --cflags --libs libcrypto)
# The DiPlay-style UI: LVGL 9.2 (git submodule, fetched here when missing), compiled once into build/liblvgl.a.
LVGL_DIR = third_party/lvgl
$(shell [ -f $(LVGL_DIR)/lvgl.h ] || git submodule update --init $(LVGL_DIR) >&2)
LVGL_SRC = $(shell find $(LVGL_DIR)/src -name '*.c' 2>/dev/null)
LVGL_OBJ = $(patsubst %.c,build/%.o,$(LVGL_SRC))
UI_FLAGS = -DLV_CONF_INCLUDE_SIMPLE -I$(LVGL_DIR) -DDIPLAY_VERSION='"$(shell git describe --always --dirty 2>/dev/null || echo dev)"'
PROTO = src/bplist.c src/tlv8.c src/crypto.c src/pairing.c
IAP2 = src/iap2.c src/mfi.c

# Bluetooth (BlueZ libbluetooth) for the wireless bootstrap; build with BT=0 where it is missing.
BT ?= 1
ifeq ($(BT),1)
BT_SRC = src/bt.c
BT_FLAGS = -DHAVE_BT $(shell pkg-config --cflags --libs bluez)
endif

# Wired USB CarPlay needs libimobiledevice (Lockdown + com.apple.carkit.service over usbmuxd): build IMD=1.
ifeq ($(IMD),1)
IMD_FLAGS = -DHAVE_IMOBILEDEVICE $(shell pkg-config --cflags --libs libimobiledevice-1.0)
endif

all: diplay replay fake_iphone test_pacer test_proto

diplay: src/main.c src/airplay.c src/mdns.c src/touch.c src/video.c src/audio.c src/pacer.c src/usb.c src/wifi.c src/mic.c \
        src/ui.c src/screen.c src/settings.c $(PROTO) $(IAP2) $(BT_SRC) build/liblvgl.a
	$(CC) $(CFLAGS) $(UI_FLAGS) $(filter %.c,$^) build/liblvgl.a -o $@ $(MEDIA) $(SSL) $(BT_FLAGS) $(IMD_FLAGS) -lpthread -lm
	$(MAKE) usbmuxd_carplay.so

# Loaded into usbmuxd 1.1.1 by diplay -u so that it keeps CarPlay's USB configuration (see the file).
usbmuxd_carplay.so: tools/usbmuxd_carplay.c
	$(CC) $(filter-out -fsanitize% -fno-sanitize%,$(CFLAGS)) -shared -fPIC $< -o $@ -ldl # never sanitized: it runs inside usbmuxd

build/liblvgl.a: $(LVGL_OBJ)
	ar rcs $@ $^

build/%.o: %.c src/lv_conf.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -w -DLV_CONF_INCLUDE_SIMPLE -I$(LVGL_DIR) -c $< -o $@

replay: src/pacer.c src/video.c src/audio.c src/screen.c tools/replay.c
	$(CC) $(CFLAGS) $^ -o $@ $(MEDIA) -lpthread -lm

fake_iphone: tools/fake_iphone.c $(PROTO) $(IAP2)
	$(CC) $(CFLAGS) $^ -o $@ $(MEDIA) $(SSL) -lpthread -lm

test_pacer: src/pacer.c tests/test_pacer.c
	$(CC) $(CFLAGS) $^ -o $@

test_proto: tests/test_proto.c tests/ui_stub.c src/usb.c $(PROTO) $(IAP2)
	$(CC) $(CFLAGS) $^ -o $@ $(SSL)

test: test_pacer test_proto
	./test_pacer
	./test_proto
	python3 -I tests/test_helper_wifi.py
	python3 -I tests/test_launcher_contract.py
	$(MAKE) -C launcher test

# The installable app: diplay_<version>_<arch>.deb (menu entry, window, settings). sudo apt install ./diplay_*.deb
deb:
	packaging/build-deb.sh

# Car Launcher (launcher/): the head unit's home screen, its own package car-launcher_<version>_<arch>.deb.
launcher:
	$(MAKE) -C launcher

launcher-deb:
	$(MAKE) -C launcher deb

# A whole head unit on a new machine (asks for sudo): ./setup.sh, see README.

clean:
	rm -rf build
	rm -f diplay usbmuxd_carplay.so replay fake_iphone test_pacer test_proto
	$(MAKE) -C launcher clean

.PHONY: all test clean deb launcher launcher-deb
