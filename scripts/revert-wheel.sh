#!/bin/sh
# Revoke the ScrollClick group ACLs and membership created by setup-wheel.sh.
set -eu

if [ "$(uname -s)" != Linux ] || [ "$(id -u)" -ne 0 ]; then
    echo "Run sudo $0 on Linux." >&2
    exit 1
fi
state=/var/lib/scrollclick/wheel-user
rule=/etc/udev/rules.d/99-scrollclick.rules
old_rule=/etc/udev/rules.d/71-scrollclick.rules
module=/etc/modules-load.d/scrollclick.conf
if [ ! -f "$state" ]; then
    echo 'No managed ScrollClick wheel permission setup was found.'
    exit 0
fi
for tool in udevadm getfacl setfacl getent groupdel; do
    if ! command -v "$tool" >/dev/null; then
        echo "Missing $tool; install it before reverting." >&2
        exit 1
    fi
done

rm -f "$rule" "$module"
if [ -f "$old_rule" ] && grep -q "^# Managed by ScrollClick" "$old_rule"; then
    rm -f "$old_rule"
fi
udevadm control --reload-rules
udevadm settle
# Remove exactly our named ACL, leaving the device's original group and any
# other users/groups intact. Include all event nodes in case devices changed.
if getent group scrollclick >/dev/null; then
    for device in /dev/input/event* /dev/uinput /dev/input/uinput; do
        [ -c "$device" ] || continue
        if getfacl -cp "$device" | grep -q '^group:scrollclick:'; then
            setfacl -x g:scrollclick "$device"
        fi
    done
    groupdel scrollclick
fi
udevadm trigger --action=change --subsystem-match=input --sysname-match='event*'
udevadm trigger --action=change --subsystem-match=misc --sysname-match=uinput
udevadm settle
rm -f "$state"
rmdir /var/lib/scrollclick 2>/dev/null || true
echo 'Wheel mouse permissions reverted. Close ScrollClick and sign out and back in to refresh group membership.'
