#!/bin/sh
# Manage the configured user's device ACL without relying on session groups.
set -eu
umask 077

operation=$1
device=$2
[ -c "$device" ] || exit 0
state_dir=/var/lib/scrollclick/wheel-acls
# A reused event number after unplugging or rebooting refers to a new device
# node. Record ACLs by boot and inode so they are restored on the right node.
record="$state_dir/$(cat /proc/sys/kernel/random/boot_id)-$(stat -Lc '%d-%i-%t-%T' "$device")"

user_acl() {
    getfacl -cpn "$device" | awk -F: -v uid="$1" '$1 == "user" && $2 == uid {print substr($3, 1, 3)}'
}

case "$operation" in
    grant)
        uid=$3
        required=$4
        previous=$(user_acl "$uid")
        permissions=$previous
        if [ -z "$permissions" ]; then
            # Preserve access the account already has through other groups.
            groups=$(id -G "$uid")
            owning_group=$(stat -Lc '%g' "$device")
            permissions=$(getfacl -cpn "$device" | awk -F: -v groups="$groups" -v owning="$owning_group" '
                BEGIN { mask = "rwx" }
                $1 == "group" {
                    group = $2 == "" ? owning : $2
                    if (index(" " groups " ", " " group " ")) {
                        matched = 1
                        for (i = 1; i <= 3; i++)
                            if (substr($3, i, 1) != "-") bits[i] = substr($3, i, 1)
                    }
                }
                $1 == "mask" { mask = $3 }
                $1 == "other" { other = $3 }
                END {
                    if (!matched) { print substr(other, 1, 3); exit }
                    for (i = 1; i <= 3; i++) printf "%s", bits[i] && substr(mask, i, 1) != "-" ? bits[i] : "-"
                    print ""
                }')
        fi
        write=-
        execute=-
        case "$required$permissions" in *w*) write=w ;; esac
        case "$permissions" in ??x) execute=x ;; esac
        granted=r$write$execute
        [ "$previous" != "$granted" ] || exit 0

        mkdir -p "$state_dir"
        original=${previous:-absent}
        if [ -f "$record" ]; then
            read -r saved_uid original saved_grant < "$record"
            [ "$saved_uid" = "$uid" ] || exit 1
        fi
        # Save the original entry before changing the device ACL.
        printf '%s %s %s\n' "$uid" "$original" "$granted" > "$record"
        setfacl -m "u:$uid:$granted" "$device"
        ;;
    revert)
        [ -f "$record" ] || exit 0
        read -r uid original granted < "$record"
        if [ "$(user_acl "$uid")" = "$granted" ]; then
            if [ "$original" = absent ]; then
                setfacl -x "u:$uid" "$device"
            else
                setfacl -m "u:$uid:$original" "$device"
            fi
        fi
        rm -f "$record"
        ;;
    *) exit 2 ;;
esac
