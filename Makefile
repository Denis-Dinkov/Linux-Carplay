CFLAGS ?= -O2 -Wall -Wextra
CFLAGS += -D_GNU_SOURCE -Isrc
MEDIA = $(shell pkg-config --cflags --libs libavcodec libavutil libswscale libswresample alsa)
SSL = $(shell pkg-config --cflags --libs libcrypto)
PROTO = src/bplist.c src/tlv8.c src/crypto.c src/pairing.c
IAP2 = src/iap2.c src/mfi.c

# Bluetooth (BlueZ libbluetooth) for the wireless bootstrap; build with BT=0 where it is missing.
BT ?= 1
ifeq ($(BT),1)
BT_SRC = src/bt.c
BT_FLAGS = -DHAVE_BT $(shell pkg-config --cflags --libs bluez)
endif

# Wired USB trigger via libimobiledevice (lockdown CarKit). Build IMD=1 where the iPhone needs the nudge;
# without it, wired still runs once the iPhone exposes its NCM interface on its own.
ifeq ($(IMD),1)
IMD_FLAGS = -DHAVE_IMOBILEDEVICE $(shell pkg-config --cflags --libs libimobiledevice-1.0)
endif

all: diplay replay fake_iphone test_pacer test_proto

diplay: src/main.c src/airplay.c src/mdns.c src/touch.c src/video.c src/audio.c src/pacer.c src/usb.c $(PROTO) $(IAP2) $(BT_SRC)
	$(CC) $(CFLAGS) $^ -o $@ $(MEDIA) $(SSL) $(BT_FLAGS) $(IMD_FLAGS) -lpthread -lm

replay: src/pacer.c src/video.c src/audio.c tools/replay.c
	$(CC) $(CFLAGS) $^ -o $@ $(MEDIA) -lpthread -lm

fake_iphone: tools/fake_iphone.c $(PROTO) $(IAP2)
	$(CC) $(CFLAGS) $^ -o $@ $(MEDIA) $(SSL) -lpthread -lm

test_pacer: src/pacer.c tests/test_pacer.c
	$(CC) $(CFLAGS) $^ -o $@

test_proto: tests/test_proto.c $(PROTO) $(IAP2)
	$(CC) $(CFLAGS) $^ -o $@ $(SSL)

test: test_pacer test_proto
	./test_pacer
	./test_proto

clean:
	rm -f diplay replay fake_iphone test_pacer test_proto

.PHONY: all test clean
