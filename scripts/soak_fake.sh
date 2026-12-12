#!/bin/sh
# Stability and performance soak with the fake iPhone (no phone, no cable needed). Runs on the Ubuntu laptop
# (sudo, needs ffmpeg) and inside the test VM (vm/run.sh soak).
#   1. asan      test_proto and a 60 s session built with AddressSanitizer + UBSan (glibc only; skipped on
#                musl, where the VM's Valgrind gives false alarms)
#   2. soak      MINUTES of video + audio with Wi-Fi-like stalls and 2% loss on a UBSan build; memory (RSS)
#                and CPU sampled every 30 s into soak.csv
#   3. reconnect RECONNECTS sessions killed abruptly (kill -9) at a random moment, then one clean session:
#                diplay must survive all of them and RSS must not keep growing
# Ends with SOAK PASS or SOAK FAIL and the reasons.
#   sudo scripts/soak_fake.sh            MINUTES=30 RECONNECTS=30 IFACE=lo by default on a laptop
set -u
cd "$(dirname "$0")/.."
SRC=$(pwd)
MINUTES=${MINUTES:-30}
RECONNECTS=${RECONNECTS:-30}
FPS=${FPS:-20}
ONLY=${ONLY:-all}
W=${WORK:-/tmp/diplay-soak}
IFACE=${IFACE:-lo}
M=$SRC/mfi
FAIL=0
fail() { echo "SOAK FAIL: $*"; FAIL=1; }
mkdir -p "$W"
command -v ffmpeg >/dev/null || { echo "needs ffmpeg (sudo apt install ffmpeg)"; exit 2; }
[ -f "$W/test.h264" ] || ffmpeg -loglevel error -f lavfi -i testsrc2=size=1024x600:rate=$FPS -t 20 \
    -c:v libx264 -preset ultrafast -bf 0 -g $((FPS * 2)) -x264-params slices=1 "$W/test.h264"

start_diplay() { # $1: log file
    rm -rf "$W/state"
    ./diplay -s "$W/state" -m local:$M -f $FPS -t /dev/input/event0 -p "${PCM:-default}" \
        -w $IFACE -S DiPlay-Test -K testpass123 -C 36 -L 11:22:33:44:55:66 -I 7001 -N >"$1" 2>&1 &
    D=$!
    sleep 1
}
fake() { ./fake_iphone -v "$W/test.h264" -f $FPS -c $M -I 7001 "$@"; }
rss() { awk '/VmRSS/{print $2}' /proc/$1/status 2>/dev/null; }
cpu() { awk '{print $14 + $15}' /proc/$1/stat 2>/dev/null; } # utime+stime in ticks
sanitizer_hits() { grep -cE "AddressSanitizer|LeakSanitizer|runtime error" "$1"; }

echo "=== 1. AddressSanitizer + UBSan ==="
make -s clean
if make -s diplay fake_iphone test_proto SAN=1 >"$W/asan-build.log" 2>&1; then
    ./test_proto >"$W/asan-proto.log" 2>&1 || fail "test_proto under ASan (see $W/asan-proto.log)"
    start_diplay "$W/asan-diplay.log"
    fake -t 60 >"$W/asan-fake.log" 2>&1 || fail "session under ASan"
    kill -TERM $D; wait $D
    grep -q PASS "$W/asan-fake.log" || fail "ASan session did not end with PASS"
    [ "$(sanitizer_hits "$W/asan-diplay.log")" = 0 ] || fail "ASan/UBSan reports in diplay (see $W/asan-diplay.log)"
    grep -m3 -A12 -E "AddressSanitizer|runtime error" "$W/asan-diplay.log"
else
    echo "ASan unavailable here (musl?): skipped; run this script on the Ubuntu laptop"
fi
[ "$ONLY" = asan ] && { [ $FAIL = 0 ] && echo "SOAK PASS" || echo "SOAK FAIL"; exit; }

echo "=== 2. soak: $MINUTES min, UBSan build ==="
make -s clean
make -s diplay fake_iphone SAN=ub || make -s diplay fake_iphone || fail "build"
start_diplay "$W/soak-diplay.log"
echo "seconds,rss_kb,cpu_percent" >"$W/soak.csv"
HZ=$(getconf CLK_TCK)
( t=0; c0=$(cpu $D)
  while kill -0 $D 2>/dev/null; do
      sleep 30; t=$((t + 30)); c1=$(cpu $D)
      echo "$t,$(rss $D),$(( (${c1:-0} - ${c0:-0}) * 100 / (30 * HZ) ))" >>"$W/soak.csv"; c0=$c1
  done ) &
S=$!
fake -t $((MINUTES * 60)) >"$W/soak-fake.log" 2>&1
grep -q PASS "$W/soak-fake.log" || fail "soak session did not end with PASS"
kill -0 $D 2>/dev/null || fail "diplay died during the soak (see $W/soak-diplay.log)"

echo "=== 3. reconnect: $RECONNECTS abrupt drops ==="
R0=$(rss $D); R0=${R0:-0}
i=0
while [ $i -lt $RECONNECTS ]; do
    # the binary itself, not the fake() wrapper: kill -9 must hit fake_iphone, not a subshell around it
    ./fake_iphone -v "$W/test.h264" -f $FPS -c $M -I 7001 -t 30 >/dev/null 2>&1 &
    F=$!
    sleep $((2 + i % 5))
    kill -9 $F 2>/dev/null; wait $F 2>/dev/null
    sleep 2 # diplay notices the dead connection
    kill -0 $D 2>/dev/null || { fail "diplay died at reconnect $i (see $W/soak-diplay.log)"; break; }
    i=$((i + 1))
done
sleep 15 # every dropped session should be gone by now
R1=$(rss $D); R1=${R1:-0}
echo "sessions started $(grep -c 'airplay: control connection from' "$W/soak-diplay.log"), ended $(grep -cE 'airplay: session from .* ended' "$W/soak-diplay.log")"
fake -t 10 >"$W/final-fake.log" 2>&1
grep -q PASS "$W/final-fake.log" || fail "no clean session after the drops"
kill $D 2>/dev/null; kill $S 2>/dev/null

echo "=== summary ==="
awk -F, 'NR==2{first=$2} NR>1{last=$2; if($2>max)max=$2; cpu+=$3; n++}
         END{printf "RSS start %d kB, end %d kB, max %d kB; CPU avg %.0f%% of one core over %d samples\n",
             first,last,max,(n?cpu/n:0),n}' "$W/soak.csv"
echo "RSS before the drops $R0 kB, after $R1 kB"
[ "$R1" -gt $((R0 + 4096)) ] && fail "RSS grew by more than 4 MB over the drops (leak?)"
awk '/video stats/{for(i=1;i<=NF;i++){if($i~/^dropped=/){split($i,a,"=");d+=a[2]} if($i~/^late=/){split($i,b,"=");l+=b[2]}}}
     /audio stats/{for(i=1;i<=NF;i++){if($i~/^underruns=/){split($i,c,"=");u+=c[2]} if($i~/^xruns=/){split($i,x,"=");xr+=x[2]}}}
     END{printf "video dropped=%d late=%d, audio underruns=%d xruns=%d\n",d,l,u,xr}' "$W/soak-diplay.log"
grep -iE "runtime error|Illegal|Segmentation" "$W/soak-diplay.log" | head
cp "$W/soak.csv" "$SRC/soak.csv" 2>/dev/null
mkdir -p "$SRC/soak-logs" && cp "$W"/*.log "$SRC/soak-logs/" 2>/dev/null
[ $FAIL = 0 ] && echo "SOAK PASS" || echo "SOAK FAIL"
# leave the normal build behind (with the wired USB support when libimobiledevice is installed)
make -s clean && make -s all >/dev/null 2>&1
pkg-config --exists libimobiledevice-1.0 && make -s diplay IMD=1 >/dev/null 2>&1
