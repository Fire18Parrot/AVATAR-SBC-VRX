#!/bin/bash
# make.sh BASE.img.xz FILES.tar OUT.img : Radxa's original image + the receiver -> image ready to flash. On any Linux PC, without root (needs e2fsprogs, mtools, xz, sfdisk, python3).
#   BASE   radxa-a733_trixie_cli_r9.output_512.img.xz from https://github.com/radxa-build/radxa-a733/releases/tag/rsdk-r9
#   FILES  what goes into the root file system: paths from /, owned by root there (made with collect.sh)
set -euo pipefail; [ $# = 3 ] || { sed -n 2,4p "$0"; exit 2; }; BASE=$1; H=$(cd "$(dirname "$0")" && pwd); O=$3; export PATH=$PATH:/usr/sbin:/sbin
# the whole project hangs on one firmware and one kernel version: refuse everything else
echo "2d310a3d5dc5dbe477f3e8fe071f4de23b5ac1e43587c0133b77810fba0fa329  $1" | sha256sum -c --quiet || { echo "This is not the r9 image the receiver was made for: the addresses in the Wi-Fi chip and the kernel would not fit."; exit 1; }
T=$(mktemp -d "$(dirname "$O")/make.XXXX"); trap 'rm -rf "$T"' EXIT; mkdir "$T/f"; tar xf "$2" -C "$T/f"
# never put anything private into an image: IDs, keys, recordings, reports, logs
# private files are looked for by name; whoever adds a new kind of private file has to add it here
B=$(cd "$T/f" && find . \( -path './root/vrx/link*' -o -name 'authorized_keys*' -o -name 'ssh_host_*' -o -name '*.mkv' -o -path './root/vrx/reports/*' -o -name '*.log' -o -name '.bash_history' -o -name 'conf' -path './root/vrx/*' \) ); [ -z "$B" ] || { echo "private files in $2:"; echo "$B"; exit 1; }
for i in "usbnet-pc usr/local/sbin/usbnet-pc 755" "usbnet-pc.service etc/systemd/system/usbnet-pc.service 644" "90-usbnet-pc.conf etc/NetworkManager/conf.d/90-usbnet-pc.conf 644" "avatar-vrx.service etc/systemd/system/avatar-vrx.service 644" "avatar-files.service etc/systemd/system/avatar-files.service 644" "avatar-files.conf etc/avatar-files.conf 644" "avatar-files.xml etc/avahi/services/avatar-files.service 644"; do set -- $i; install -Dm$3 "$H/$1" "$T/f/$2"; done
# the vendor's Wi-Fi and Bluetooth drivers must not load by themselves: the chip is ours. stepstart.sh loads our copy by hand
install -Dm644 /dev/stdin "$T/f/etc/modprobe.d/avatar-raw.conf" <<< $'blacklist aic8800_fdrv\nblacklist aic8800_fdrv_usb\nblacklist aic_btusb\nblacklist aic_btusb_usb'
mkdir -p "$T/f/root/vrx/rec" "$T/f/etc/systemd/system/multi-user.target.wants"
for s in usbnet-pc avatar-vrx avatar-files; do ln -sf /etc/systemd/system/$s.service "$T/f/etc/systemd/system/multi-user.target.wants/$s.service"; done
for s in kmsconvt@tty1 lightdm; do ln -sf /dev/null "$T/f/etc/systemd/system/$s.service"; done   # the text console would own the display; lightdm only fails again and again
echo "unpacking the original"; xz -dc -T0 "$BASE" > "$O"
# the last partition is the root file system; "?offset=" lets e2fsprogs work inside the image, so nothing has to be mounted and nobody has to be root
S=$(sfdisk -J "$O" | python3 -I -c 'import json,sys; print(json.load(sys.stdin)["partitiontable"]["partitions"][-1]["start"]*512)'); D="$O?offset=$S"
# Radxa's settings for the first start, on the first partition: SSH stays on (reachable over the USB cable), no second account "rock"
export MTOOLS_SKIP_CHECK=1; P1="$O@@$(sfdisk -J "$O" | python3 -I -c 'import json,sys; print(json.load(sys.stdin)["partitiontable"]["partitions"][0]["start"]*512)')"
# first make sure that the lines are the expected ones: grep -v would silently do nothing otherwise
mcopy -n -i "$P1" ::before.txt "$T/before.old"; grep -q '^disable_service ssh$' "$T/before.old" && grep -q '^add_user rock rock$' "$T/before.old"
grep -vE '^(disable_service ssh(\.socket)?|if headless enable_service ssh|add_user rock rock|user_append_group rock .*)$' "$T/before.old" > "$T/before.txt"; mcopy -o -i "$P1" "$T/before.txt" ::before.txt
mcopy -n -i "$P1" ::before.txt "$T/before.now"; cmp "$T/before.txt" "$T/before.now"
# boot screen: theme, the start file with it, and the kernel option without which the serial console switches it off
B=$H/../boot; for i in "$B"/avatar/*; do install -Dm644 "$i" "$T/f/usr/share/plymouth/themes/avatar/${i##*/}"; done; install -Dm644 "$B/plymouthd.conf" "$T/f/etc/plymouth/plymouthd.conf"
# the initrd is unpacked by the kernel before the card can be read: only from there can a picture show early
I=$(debugfs -R "ls -p /boot" "$D" 2>/dev/null | grep -oE 'initrd\.img-[^/]+' | head -1); [ -n "$I" ]; mkdir -p "$T/f/boot/extlinux" "$T/f/etc/kernel"
debugfs -R "dump /boot/$I $T/initrd" "$D" 2>/dev/null; python3 -I "$B/initrd.py" "$T/initrd" "$T/f/boot/$I"
for i in boot/extlinux/extlinux.conf etc/kernel/cmdline; do debugfs -R "dump /$i $T/x" "$D" 2>/dev/null; sed 's/ splash / splash plymouth.ignore-serial-consoles /' "$T/x" > "$T/f/$i"; grep -q ' splash plymouth.ignore-serial-consoles ' "$T/f/$i"; done
# write the tree with debugfs: folders, files, links, then owner and mode
python3 -I - "$T/f" "$T/cmd" <<'P'
import os,sys,stat
root,out=sys.argv[1:]; c=[]
for d,ds,fs in os.walk(root):
    r='/'+os.path.relpath(d,root) if d!=root else ''
    for n in sorted(ds+fs):
        p=os.path.join(d,n); q=r+'/'+n; st=os.lstat(p); m=stat.S_IMODE(st.st_mode)
        # debugfs has no quoting: a name with a space would write something else
        assert not set(q)&set(' "\n'),q
        if stat.S_ISLNK(st.st_mode): c+=['rm '+q,'symlink '+q+' '+os.readlink(p)]
        elif stat.S_ISDIR(st.st_mode): c+=['mkdir '+q]
        else: c+=['rm '+q,'write '+p+' '+q]+['sif %s %s %s'%(q,k,v) for k,v in (('mode','0%o'%(0o100000|(0o755 if m&0o100 else 0o644))),('uid','0'),('gid','0'))]
open(out,'w').write('\n'.join(c)+'\n')
P
# debugfs returns 0 even when it fails, so its text is searched, and then every file is compared below
debugfs -w -f "$T/cmd" "$D" > "$T/log" 2>&1; ! grep -iE "no space|not enough|Could not allocate|while writing" "$T/log" || exit 1
# compare every file with what is in the image now
n=0; while read -r f; do debugfs -R "dump $f $T/x" "$D" 2>/dev/null; cmp -s "$T/x" "$T/f$f" || { echo "differs: $f"; exit 1; }; rm -f "$T/x"; n=$((n+1)); done < <(cd "$T/f" && find . -type f | sed 's/^\.//')
# 1 = "errors were corrected", fine; more is not
rc=0; e2fsck -fp "$D" > "$T/fsck" 2>&1 || rc=$?; [ $rc -le 1 ] || { cat "$T/fsck"; exit 1; }
echo "$n files in, file system clean: $O"
