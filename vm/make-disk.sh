#!/bin/sh
# Builds vm/disk.img: Alpine armv7 (Cortex-A7) root filesystem with the kernel modules the VM needs.
# Run on the macOS host. Needs: brew install qemu e2fsprogs squashfs
set -eu
cd "$(dirname "$0")"
VER=3.24.4
BASE=https://dl-cdn.alpinelinux.org/alpine/v${VER%.*}/releases/armv7
MKFS=/opt/homebrew/opt/e2fsprogs/sbin/mkfs.ext4

mkdir -p cache
for f in alpine-netboot-$VER-armv7.tar.gz alpine-minirootfs-$VER-armv7.tar.gz; do
    [ -f cache/$f ] || curl -fsSL -o cache/$f $BASE/$f
    (cd cache && curl -fsSL $BASE/$f.sha256 | shasum -a 256 -c -)
done
tar -C cache -xzf cache/alpine-netboot-$VER-armv7.tar.gz boot/vmlinuz-lts boot/initramfs-lts boot/modloop-lts

rm -rf cache/rootfs
mkdir cache/rootfs
tar -C cache/rootfs -xzf cache/alpine-minirootfs-$VER-armv7.tar.gz
# -f: macOS is case-insensitive, so a few netfilter pairs (xt_dscp/xt_DSCP) collide; none are used here.
unsquashfs -q -f -d cache/modloop cache/boot/modloop-lts
mkdir -p cache/rootfs/lib
cp -R cache/modloop/modules cache/rootfs/lib/

# Alpine's netboot initramfs has no ext4 driver, so boot through a minimal one of our own:
# musl busybox + the block/ext4 modules in dependency order, then switch_root to /dev/vda.
KVER=$(ls cache/modloop/modules | grep -- -lts)
I=cache/initrd
rm -rf $I
mkdir -p $I/bin $I/lib $I/mod $I/dev $I/proc $I/sys $I/newroot
cp cache/rootfs/bin/busybox $I/bin/
cp cache/rootfs/lib/ld-musl-armhf.so.1 $I/lib/
for m in drivers/virtio/virtio_ring drivers/virtio/virtio drivers/virtio/virtio_mmio drivers/block/virtio_blk \
         lib/crc/crc16 fs/mbcache fs/jbd2/jbd2 fs/ext4/ext4; do
    cp cache/modloop/modules/$KVER/kernel/$m.ko $I/mod/
done
cat > $I/init <<'INIT'
#!/bin/busybox sh
/bin/busybox --install -s /bin
mount -t devtmpfs dev /dev
mount -t proc proc /proc
for m in virtio_ring virtio virtio_mmio virtio_blk crc16 mbcache jbd2 ext4; do insmod /mod/$m.ko; done
for i in 1 2 3 4 5 6 7 8 9 10; do [ -b /dev/vda ] && break; sleep 0.2; done
mount -t ext4 /dev/vda /newroot || exec sh
umount /proc
mount --move /dev /newroot/dev
exec switch_root /newroot /sbin/init
INIT
chmod 755 $I/init
(cd $I && find . | cpio -o -H newc 2>/dev/null | gzip -9) > cache/initramfs-diplay
rm -rf $I cache/modloop

R=cache/rootfs
cp guest/init.sh $R/etc/init.sh
chmod 755 $R/etc/init.sh
cat > $R/etc/inittab <<'EOF'
::sysinit:/etc/init.sh
ttyAMA0::respawn:/bin/login -f root
::ctrlaltdel:/sbin/reboot
::shutdown:/bin/umount -a -r
EOF
printf 'https://dl-cdn.alpinelinux.org/alpine/v%s/main\nhttps://dl-cdn.alpinelinux.org/alpine/v%s/community\n' "${VER%.*}" "${VER%.*}" > $R/etc/apk/repositories
echo 'nameserver 10.0.2.3' > $R/etc/resolv.conf
echo diplay-vm > $R/etc/hostname
cat > $R/etc/profile.d/diplay.sh <<'EOF'
echo "DiPlay Linux test VM: Cortex-A7 x$(nproc), $(awk '/MemTotal/{print int($2/1024)}' /proc/meminfo) MB RAM. Project at /src."
echo "  /src/vm/guest/test.sh   build and run the smoothness test"
EOF

rm -f disk.img
$MKFS -q -F -L root -d $R disk.img 2G
rm -rf $R
echo "disk.img ready. Start with: vm/run.sh build   (first boot installs the toolchain)"
