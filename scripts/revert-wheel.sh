#!/bin/sh
# Revoke the device ACLs and group membership created by setup-wheel.sh.
set -eu

if [ "$(uname -s)" != Linux ] || [ "$(id -u)" -ne 0 ]; then
    echo "Run sudo $0 on Linux." >&2
    exit 1
fi
state=/var/lib/scrollclick/wheel-user
helper=/var/lib/scrollclick/wheel-access.sh
acl_state=/var/lib/scrollclick/wheel-acls
rule=/etc/udev/rules.d/99-scrollclick.rules
old_rule=/etc/udev/rules.d/71-scrollclick.rules
module=/etc/modules-load.d/scrollclick.conf
if [ ! -f "$state" ] && [ ! -d "$acl_state" ] && [ ! -e "$helper" ]; then
    echo 'No managed ScrollClick wheel permission setup was found.'
    exit 0
fi
for tool in udevadm getfacl setfacl getent groupdel stat awk; do
    if ! command -v "$tool" >/dev/null; then
        echo "Missing $tool; install it before reverting." >&2
        exit 1
    fi
done

if [ -d "$acl_state" ] && [ ! -x "$helper" ]; then
    script_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
    if [ ! -x "$script_dir/wheel-access.sh" ]; then
        echo 'Missing wheel-access.sh; reinstall the scripts before reverting.' >&2
        exit 1
    fi
    install -m 0755 "$script_dir/wheel-access.sh" "$helper"
fi
rm -f "$rule" "$module"
if [ -f "$old_rule" ] && grep -q "^# Managed by ScrollClick" "$old_rule"; then
    rm -f "$old_rule"
fi
udevadm control --reload-rules
udevadm settle
# Restore only ACL entries managed by ScrollClick. The helper checks the
# device identity and leaves independently changed user permissions alone.
for device in /dev/input/event* /dev/uinput /dev/input/uinput; do
    [ -c "$device" ] || continue
    if [ -x "$helper" ]; then
        "$helper" revert "$device"
    fi
    if getfacl -cp "$device" | grep -q '^group:scrollclick:'; then
        setfacl -x g:scrollclick "$device"
    fi
done
if getent group scrollclick >/dev/null; then
    groupdel scrollclick
fi
if [ -d "$acl_state" ]; then
    find "$acl_state" -type f -delete
    rmdir "$acl_state"
fi
rm -f "$helper"
udevadm trigger --action=change --subsystem-match=input --sysname-match='event*'
udevadm trigger --action=change --subsystem-match=misc --sysname-match=uinput
udevadm settle
rm -f "$state"
rmdir /var/lib/scrollclick 2>/dev/null || true
echo 'Wheel mouse permissions reverted. Close ScrollClick and sign out and back in to refresh group membership.'
