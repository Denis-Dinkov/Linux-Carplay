#!/bin/sh
# Boot script inside the VM (busybox init sysinit).
mount -t proc proc /proc
mount -o remount,rw /
mount -t sysfs sys /sys
mount -t devtmpfs dev /dev 2>/dev/null
mkdir -p /dev/pts /dev/shm
mount -t devpts devpts /dev/pts
mount -t tmpfs tmpfs /dev/shm

# The disk was built on macOS as a normal user: give the system back to root once.
if [ ! -f /etc/.owned ]; then
    chown -R 0:0 /bin /etc /lib /sbin /usr /var /root /home /opt /srv /media /mnt /run /tmp 2>/dev/null
    chmod 1777 /tmp
    touch /etc/.owned
fi

# No RTC driver at boot: take the host's time from the kernel command line (TLS for apk needs it).
t=$(sed -n 's/.*diplay.time=\([0-9]*\).*/\1/p' /proc/cmdline)
[ -n "$t" ] && date -u -s "@$t" >/dev/null

for m in virtio_net virtio_gpu virtio_input virtio_snd 9pnet_virtio 9p evdev; do modprobe $m 2>/dev/null; done

hostname -F /etc/hostname
ip link set lo up
ip link set eth0 up
ip addr add 10.0.2.15/24 dev eth0
ip route add default via 10.0.2.2

mkdir -p /src
mount -t 9p -o trans=virtio,version=9p2000.L,msize=262144 src /src

# Everything after mounting lives in /src so it can change without rebuilding the disk.
[ -f /src/vm/guest/boot.sh ] && . /src/vm/guest/boot.sh
