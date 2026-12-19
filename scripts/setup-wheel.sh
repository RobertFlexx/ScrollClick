#!/bin/sh
# Grant access to selected wheel-mouse event nodes and uinput.
set -eu

if [ "$(uname -s)" != Linux ]; then
    echo 'This setup is for Linux evdev. X11 and Windows need no device permission setup.' >&2
    exit 1
fi
if [ "$(id -u)" -ne 0 ]; then
    echo "Run sudo $0 [username]" >&2
    exit 1
fi
if [ "$#" -gt 1 ]; then
    echo "Usage: $0 [username]" >&2
    exit 1
fi
user=${1:-${SUDO_USER:-}}
if [ -z "$user" ] || [ "$(id -u "$user")" -eq 0 ]; then
    echo 'Specify the non-root desktop user.' >&2
    exit 1
fi
for tool in udevadm setfacl getfacl getent groupadd usermod modprobe stat awk; do
    if ! command -v "$tool" >/dev/null; then
        echo "Missing $tool. Install the ACL, udev and kernel module utilities first." >&2
        exit 1
    fi
done

state=/var/lib/scrollclick/wheel-user
helper=/var/lib/scrollclick/wheel-access.sh
script_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
uid=$(id -u "$user")
if [ ! -f "$script_dir/wheel-access.sh" ]; then
    echo "Missing wheel-access.sh. Reinstall or use the complete source checkout." >&2
    exit 1
fi
rule=/etc/udev/rules.d/99-scrollclick.rules
old_rule=/etc/udev/rules.d/71-scrollclick.rules
module=/etc/modules-load.d/scrollclick.conf
if [ -f "$state" ]; then
    if [ "$(cat "$state")" != "$user" ]; then
        echo 'A different user is configured. Run revert-wheel.sh first.' >&2
        exit 1
    fi
else
    if getent group scrollclick >/dev/null || [ -e "$rule" ] || [ -e "$old_rule" ] || [ -e "$module" ] || [ -e "$helper" ] || [ -d /var/lib/scrollclick/wheel-acls ]; then
        echo 'An existing ScrollClick group or configuration was found. Inspect it before setup.' >&2
        exit 1
    fi
    install -d -m 0755 /var/lib/scrollclick
    umask 022
    printf '%s\n' "$user" > "$state"
fi
if ! getent group scrollclick >/dev/null; then
    groupadd --system scrollclick
fi
usermod -aG scrollclick "$user"
install -m 0755 "$script_dir/wheel-access.sh" "$helper"

install -d -m 0755 /etc/udev/rules.d /etc/modules-load.d
# The hundreds hex digit of the relative capabilities contains REL_WHEEL
# (bit 8) and REL_WHEEL_HI_RES (bit 11). Never select keyboard interfaces.
# ACLs retain the original device owner and group, including desktop access.
acl=$(command -v setfacl)
cat > "$rule" <<RULE
# Managed by ScrollClick setup-wheel.sh.
ACTION!="remove", SUBSYSTEM=="input", KERNEL=="event[0-9]*", ENV{ID_INPUT_MOUSE}=="1", ENV{ID_INPUT_KEYBOARD}!="1", ATTRS{name}!="ScrollClick: *", ATTRS{capabilities/rel}=="*[135789abcdef][0-9a-f][0-9a-f]", RUN+="$acl -m g:scrollclick:r-- %N", RUN+="$helper grant %N $uid r--"
ACTION!="remove", SUBSYSTEM=="misc", KERNEL=="uinput", RUN+="$acl -m g:scrollclick:rw- %N", RUN+="$helper grant %N $uid rw-"
RULE
printf '# Managed by ScrollClick setup-wheel.sh.\nuinput\n' > "$module"
chmod 0644 "$rule" "$module"
# Replace the earlier rule if this setup is being upgraded. The late filename
# ensures the dedicated ACL is applied after other seat-access rules.
if [ -f "$old_rule" ] && grep -q "^# Managed by ScrollClick" "$old_rule"; then
    rm -f "$old_rule"
fi
if [ ! -c /dev/uinput ] && [ ! -c /dev/input/uinput ]; then
    modprobe uinput
fi
udevadm control --reload-rules
udevadm trigger --action=change --subsystem-match=input --sysname-match='event*'
udevadm trigger --action=change --subsystem-match=misc --sysname-match=uinput
udevadm settle

if [ -c /dev/uinput ]; then
    uinput=/dev/uinput
else
    uinput=/dev/input/uinput
fi
if [ ! -c "$uinput" ] || ! getfacl -cp "$uinput" | grep -q '^group:scrollclick:rw-'; then
    echo 'uinput group access could not be confirmed. Check udev logs and run ScrollClick --diagnose.' >&2
else
    echo 'Wheel mouse permissions installed.'
fi
echo "The setup grants $user direct device access, including in existing desktop sessions."
echo "Run scrollclick --diagnose to check access."
echo 'Use revert-wheel.sh to remove the permission setup.'
