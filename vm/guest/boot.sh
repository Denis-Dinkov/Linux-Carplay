# Sourced by /etc/init.sh at every boot, after /src is mounted.
modprobe virtio_snd 2>/dev/null  # older disks loaded the wrong module name
PKGS="build-base pkgconf linux-headers ffmpeg ffmpeg-dev alsa-lib-dev alsa-utils openssl openssl-dev bluez-dev libimobiledevice-dev"
if ! apk info -e $PKGS >/dev/null 2>&1; then
    echo "installing toolchain (needs internet)..."
    apk add --no-progress $PKGS
fi

# vm/run.sh soak: stability/performance soak (scripts/soak_fake.sh), then power off.
if grep -q diplay.soak /proc/cmdline; then
    MINUTES=$(sed -n 's/.*diplay.minutes=\([0-9]*\).*/\1/p' /proc/cmdline) \
        ONLY=$(sed -n 's/.*diplay.only=\([a-z]*\).*/\1/p' /proc/cmdline) WORK=/root IFACE=eth0 \
        /src/scripts/soak_fake.sh 2>&1
    echo "AUTOTEST DONE"
    poweroff -f
fi

# vm/run.sh test: run the test on the serial console, then power off.
if grep -q diplay.autotest /proc/cmdline; then
    /src/vm/guest/test.sh 2>&1 || echo "AUTOTEST FAILED"
    echo "AUTOTEST DONE"
    grep -q diplay.keep /proc/cmdline || poweroff -f
fi
