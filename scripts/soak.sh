#!/bin/sh
# Stability/performance log for a real CarPlay session. Runs diplay, samples its memory (RSS) and CPU
# every 30 s into soak.csv, and on Ctrl+C prints a summary from those samples and diplay.log.
#   sudo scripts/soak.sh [diplay options]        default: -u -m local:mfi -p plughw:0,0
# Build first with: make diplay IMD=1          (or make diplay IMD=1 SAN=1 for AddressSanitizer)
set -u
cd "$(dirname "$0")/.."
[ $# -eq 0 ] && set -- -u -m local:mfi -p plughw:0,0
./diplay "$@" >diplay.log 2>&1 &
D=$!
HZ=$(getconf CLK_TCK)
echo "seconds,rss_kb,cpu_percent" >soak.csv
echo "diplay running (pid $D); logging to diplay.log and soak.csv. Ctrl+C to stop."

summary() {
    kill -INT $D 2>/dev/null; sleep 1
    echo
    awk -F, 'NR==2{first=$2} NR>1{last=$2; if($2>max)max=$2; cpu+=$3; n++}
             END{printf "RSS start %d kB, end %d kB, max %d kB; CPU avg %.0f%% of one core (%d samples)\n",
                 first,last,max,(n?cpu/n:0),n}' soak.csv
    awk '/video stats/{for(i=1;i<=NF;i++){if($i~/^dropped=/){split($i,a,"=");d+=a[2]} if($i~/^late=/){split($i,b,"=");l+=b[2]}}}
         /audio stats/{for(i=1;i<=NF;i++){if($i~/^underruns=/){split($i,c,"=");u+=c[2]} if($i~/^xruns=/){split($i,x,"=");xr+=x[2]}}}
         END{printf "video dropped=%d late=%d, audio underruns=%d xruns=%d\n",d,l,u,xr}' diplay.log
    grep -ciE "AddressSanitizer|runtime error" diplay.log | awk '{print "sanitizer reports: " $1}'
    echo "send soak.csv and diplay.log"
    exit 0
}
trap summary INT TERM

c0=$(awk '{print $14 + $15}' /proc/$D/stat 2>/dev/null || echo 0)
t=0
while kill -0 $D 2>/dev/null; do
    sleep 30 & wait $!
    t=$((t + 30))
    c1=$(awk '{print $14 + $15}' /proc/$D/stat 2>/dev/null || echo "$c0")
    echo "$t,$(awk '/VmRSS/{print $2}' /proc/$D/status 2>/dev/null || echo 0),$(( (c1 - c0) * 100 / (30 * HZ) ))" >>soak.csv
    c0=$c1
done
echo "diplay exited on its own (crash?): last lines of diplay.log:"
tail -20 diplay.log
summary
