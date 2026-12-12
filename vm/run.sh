#!/bin/sh
# Starts the test VM, sized like the Bonroad SY-9010 head unit as far as it is known:
#   ARMv7 Cortex-A7, 2 cores, 128 MB RAM, 1024x600 screen, touch, stereo audio.
# The real SoC is unidentified (likely Allwinner T113-S3 or SigmaStar SSD202D, both Cortex-A7 x2 / 128 MB).
# QEMU emulates the CPU in software, so it is slower than the real chip, and has no hardware H.264 decoder.
#
#   vm/run.sh          device profile: 2 cores, 128 MB
#   vm/run.sh build    1 GB RAM for the first boot (package install) and compiling
#   vm/run.sh test     device profile, headless: builds, runs the replay test, powers off
#   vm/run.sh demo     device profile with the window: runs the same test on screen, stays up
#   vm/run.sh soak [N] device profile, headless: N-minute soak (default 30) and reconnects; see soak.csv
set -eu
cd "$(dirname "$0")"
[ -f disk.img ] || { echo "run vm/make-disk.sh first"; exit 1; }
MEM=128 EXTRA="" DISPLAY_OPT="-display cocoa" AUDIO=coreaudio
[ "${1:-}" = build ] && MEM=1024
[ "${1:-}" = test ] && EXTRA=" diplay.autotest" DISPLAY_OPT="-display none" AUDIO=none
# vm/run.sh ui: headless with a monitor socket; vm/ui-shots.sh saves a screendump of every page
[ "${1:-}" = ui ] && EXTRA=" diplay.ui" DISPLAY_OPT="-display none -monitor unix:qmon.sock,server,nowait" AUDIO=none
[ "${1:-}" = soak ] && EXTRA=" diplay.soak diplay.minutes=${2:-30} diplay.only=${3:-all}" DISPLAY_OPT="-display none" AUDIO=none
[ "${1:-}" = demo ] && EXTRA=" diplay.autotest diplay.keep" # window + the test, stays up afterwards

exec qemu-system-arm \
    -M virt,highmem=off -cpu cortex-a7 -smp 2 -m $MEM \
    -global virtio-mmio.force-legacy=false \
    -kernel cache/boot/vmlinuz-lts -initrd cache/initramfs-diplay \
    -append "console=ttyAMA0 drm_kms_helper.drm_fbdev_overalloc=200 vt.global_cursor_default=0 quiet diplay.time=$(date -u +%s)$EXTRA" \
    -drive file=disk.img,if=none,format=raw,id=hd -device virtio-blk-device,drive=hd \
    -netdev user,id=net -device virtio-net-device,netdev=net \
    -device virtio-gpu-device,xres=1024,yres=600 \
    -device virtio-tablet-device \
    -audiodev $AUDIO,id=snd -device virtio-sound-device,audiodev=snd \
    -fsdev local,id=src,path=..,security_model=none -device virtio-9p-device,fsdev=src,mount_tag=src \
    $DISPLAY_OPT -serial mon:stdio
