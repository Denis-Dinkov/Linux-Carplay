#!/bin/sh
# Inside the VM: build, run unit tests, then two end-to-end runs on the head-unit profile:
#   1. replay: the pacing/jitter pipeline alone with Wi-Fi-like stalls
#   2. diplay + fake_iphone: the whole AirPlay/CarPlay session (pairing, MFi, SETUP, encrypted video and audio)
set -eu
cd /src
ls /dev/fb* /dev/snd/* /dev/input/* 2>&1 | tr "\n" " "; echo
make clean all
rm -f diplay && make diplay IMD=1 # the wired build (libimobiledevice); the wireless session below runs on it too
./test_pacer
./test_proto
FPS=${FPS:-20}
T=${SECONDS_TO_RUN:-20}
if [ ! -f /root/test.h264 ]; then
    # Like the iPhone's stream: 1024x600, no B-frames, one slice, keyframe every 2 s.
    ffmpeg -loglevel error -f lavfi -i testsrc2=size=1024x600:rate=$FPS -t 20 \
        -c:v libx264 -preset ultrafast -bf 0 -g $((FPS * 2)) -x264-params slices=1 /root/test.h264
fi
free -m | sed -n 2p
# Sound clock check: 5 s of audio should take 5 s to play.
S=$(date +%s.%N); aplay -q -d 5 -f dat /dev/zero 2>/dev/null; E=$(date +%s.%N)
echo "sound clock: 5 s of audio played in $(echo "$E - $S" | bc 2>/dev/null || awk "BEGIN{print $E-$S}") s"

if [ "${SKIP_REPLAY:-0}" != 1 ]; then
    echo "=== replay (pipeline only) ==="
    ./replay -v /root/test.h264 -f $FPS -a -l 2 -s 10 -S 300 -t $T
fi

echo "=== diplay + fake iPhone (full session) ==="
# A throwaway P-256 identity in DiPlay's offline-mfi layout. A real iPhone would reject it;
# here it proves the auth-setup signature path end to end.
# Prefer the real MFi identity in /src/mfi (extracted from the public APK); else generate a throwaway one.
if [ -f /src/mfi/certificate.p7b ]; then
    M=/src/mfi
    echo "using real MFi identity from /src/mfi"
else
    M=/root/test-mfi
fi
if [ "$M" = /root/test-mfi ] && [ ! -f $M/certificate.p7b ]; then
    mkdir -p $M
    openssl ecparam -name prime256v1 -genkey -noout -out $M/key.pem
    openssl pkcs8 -topk8 -nocrypt -in $M/key.pem -outform DER -out $M/identity.pk8
    openssl req -x509 -new -key $M/key.pem -subj /CN=test-accessory -days 2 -out $M/cert.pem
    openssl crl2pkcs7 -nocrl -certfile $M/cert.pem -outform DER -out $M/certificate.p7b
fi
rm -rf /root/diplay-state
# Wireless mode on the VM's network: hotspot interface eth0, iAP2 bootstrap over TCP 7001 instead of Bluetooth.
./diplay -s /root/diplay-state -m local:$M -f $FPS -t /dev/input/event0 \
    -w eth0 -S DiPlay-Test -K testpass123 -C 36 -L 11:22:33:44:55:66 -I 7001 &
D=$!
sleep 1
./fake_iphone -v /root/test.h264 -f $FPS -t $T -c $M -I 7001
echo "diplay RSS: $(awk '/VmRSS/{print $2" kB"}' /proc/$D/status)"
kill $D
