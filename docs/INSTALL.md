# Sparkle Linux Installation Guide (x86_64 UEFI)

Manual installation guide for **Sparkle Linux** using `sprk`, `systemd`, and the **Limine** UEFI and BIOS bootloader.

## 1. Prepare Installation Tools
Boot into the Sparkle Linux Live ISO and ensure partitioning tools and the latest `sprk` are available:

```bash
export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
sprk -I sprk parted dosfstools e2fsprogs
ldconfig
```

## 2. Partition and Format the Disk
Replace `/dev/vda` (or `/dev/sda` / `/dev/nvme0n1`) with your target drive:

```bash
DISK=/dev/vda
parted -s "\$DISK" mklabel gpt
parted -s "\$DISK" mkpart ESP fat32 1MiB 513MiB
parted -s "\$DISK" set 1 esp on
parted -s "\$DISK" mkpart ROOT ext4 513MiB 100%

mkfs.fat -F32 "\${DISK}1"
mkfs.ext4 -F "\${DISK}2"
```
*(For NVMe drives, partitions are named `${DISK}p1` and `${DISK}p2`.)*

## 3. Mount Filesystems and Bootstrap
Mount the root and EFI partitions, then bootstrap the base system (and optional Hyprland Wayland desktop):

```bash
mount "\${DISK}2" /mnt
mkdir -p /mnt/boot/efi
mount "\${DISK}1" /mnt/boot/efi

# Minimal base system
sprk -S /mnt base linux systemd limine sudo shadow fish nano

# Optional: Pure Wayland desktop (Hyprland)
sprk -S /mnt hyprland xkeyboard-config dejavu-fonts alacritty seatd mesa

ln -sf bash /mnt/usr/bin/sh
ln -sf ../lib/systemd/systemd /mnt/usr/bin/init
ldconfig -r /mnt
```

## 4. Configure `fstab` and Accounts
Use `PARTUUID` (supported natively by the Linux kernel without an initramfs) and create system/user accounts:

```bash
PARTUUID_EFI=\$(blkid -s PARTUUID -o value "\${DISK}1")
PARTUUID_ROOT=\$(blkid -s PARTUUID -o value "\${DISK}2")

cat << EOF > /mnt/etc/fstab
PARTUUID=$PARTUUID_ROOT  /          ext4  defaults,rw  0 1
PARTUUID=$PARTUUID_EFI   /boot/efi  vfat  umask=0077   0 2
EOF

cat << EOF > /mnt/etc/passwd
root:x:0:0:root:/root:/usr/bin/bash
systemd-network:x:998:998::/:/usr/bin/nologin
systemd-resolve:x:997:997::/:/usr/bin/nologin
systemd-timesync:x:996:996::/:/usr/bin/nologin
nobody:x:65534:65534:Nobody:/:/usr/bin/nologin
EOF

cat << EOF > /mnt/etc/group
root:x:0:
wheel:x:10:
seat:x:20:
video:x:27:
input:x:97:
users:x:100:
systemd-network:x:998:
systemd-resolve:x:997:
systemd-timesync:x:996:
nogroup:x:65534:
EOF

printf "root:*:19000:0:99999:7:::\n" > /mnt/etc/shadow
chmod 600 /mnt/etc/shadow
printf "passwd: files\ngroup: files\nshadow: files\nhosts: files dns\n" > /mnt/etc/nsswitch.conf
```

## 5. Configure Chroot, Services, and Limine Bootloader
Enter `chroot` to enable services, create a user, and install the UEFI bootloader:

```bash
chroot /mnt /bin/sh << 'EOF'
chmod 4755 /usr/bin/sudo
mkdir -p /etc/systemd/system/getty.target.wants
ln -sf /usr/lib/systemd/system/getty@.service /etc/systemd/system/getty.target.wants/getty@tty1.service
systemctl enable systemd-networkd systemd-resolved seatd

useradd -m -G wheel,seat,video,input -s /usr/bin/fish user
echo "user:sparkle" | chpasswd
echo "root:sparkle" | chpasswd
echo "%wheel ALL=(ALL:ALL) ALL" > /etc/sudoers.d/wheel
fc-cache -fv
EOF

mkdir -p /mnt/boot/efi/EFI/BOOT
cp /mnt/usr/share/limine/BOOTX64.EFI /mnt/boot/efi/EFI/BOOT/
VMLINUZ=(basename (ls /mnt/boot/vmlinuz* | head -n1))

cat << EOF > /mnt/boot/limine.conf
timeout: 3
/Sparkle Linux
    protocol: linux
    kernel_path: boot(2):/boot/$VMLINUZ
    cmdline: root=PARTUUID=$PARTUUID_ROOT rw
EOF
cp /mnt/boot/limine.conf /mnt/boot/efi/limine.conf
```

## 6. Reboot
Unmount the target filesystem and reboot into your installed system:

```bash
umount -R /mnt
reboot
```

Log in as `user` (password `sparkle`) and start Hyprland with `start-hyprland`.
