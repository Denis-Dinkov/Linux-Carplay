#!/bin/sh
# Runs vm/run.sh ui and saves vm/ui-<page>.png from the VM's screen whenever the guest says "UI SHOT <page>".
cd "$(dirname "$0")"
rm -f qmon.sock
./run.sh ui 2>&1 | while IFS= read -r line; do
    echo "$line"
    case "$line" in *"UI SHOT "*)
        page=${line##*UI SHOT }; page=$(printf %s "$page" | tr -dc 'a-z')
        printf 'screendump /tmp/ui-%s.ppm\n' "$page" | nc -U qmon.sock >/dev/null 2>&1
        sleep 1; sips -s format png /tmp/ui-$page.ppm --out ui-$page.png >/dev/null 2>&1 && echo "saved vm/ui-$page.png";;
    esac
done
