# Runs as Panel 920. Outputs only fixed state tokens and numeric process IDs.
export TMPDIR="$PWD/files"
uid=$(id -u) || exit 3
case "$uid" in ''|*[!0-9]*) exit 3 ;; esac
[ "$uid" -ge 10000 ] || exit 3
ready=files/root/private/var/idroid/home-ready
log=files/ikernel.log
request=no_backup/softvm-test.request
processing=no_backup/softvm-test.processing
result=no_backup/softvm-test.result
state() {
    rows=$(ps -w -u "$uid" -o UID,PID,STAT,NAME,ARGS 2>/dev/null) || return 1
    seen=no
    guest=idle
    while read -r owner pid stat name args; do
        [ "$owner" = "$uid" ] || continue
        if [ "$pid" = "$$" ]; then seen=yes; continue; fi
        case "$pid" in ''|*[!0-9]*) continue ;; esac
        case "$stat" in Z*|X*) continue ;; esac
        exe=$(readlink "/proc/$pid/exe" 2>/dev/null)
        first=${args%% *}
        case "${exe##*/}" in
            libpanelqemu.so|'libpanelqemu.so (deleted)') guest=vm-$pid; break ;;
            libikernel.so|'libikernel.so (deleted)') guest=native; continue ;;
        esac
        case "${first##*/}:${name##*/}" in
            libikernel.so:*|launchd:*|*:libikernel.so|*:launchd|*:SpringBoard|*:backboardd)
                guest=native; continue ;;
        esac
        # Some Android builds hide exe links. Match the actual absolute app executable
        # and this UID's registered QEMU command before accepting ps as a substitute.
        case "$args" in
            /data/app/*/lib/arm64/libpanelqemu.so' -name idroid-'*' -pidfile '*'/no_backup/softvm/'*'.pid -M virt -cpu max -accel tcg '*)
                guest=vm-$pid; break ;;
        esac
        case "${first##*/}:${name##*/}" in libpanelqemu.so:*|*:libpanelqemu.so) guest=unknown-vm ;; esac
    done <<ROWS
$rows
ROWS
    if [ "$seen" != yes ] && [ "$guest" = idle ]; then return 1; fi
    printf '%s\n' "$guest"
}
prepared() {
    [ -r files/root/sbin/launchd ] && [ -d files/disks ] || return 1
    if [ -e files/device ]; then [ "$(cat files/device)" = 'iPhone14,7' ] || return 1; fi
    for config in files/ikernel.run files/ikernel.args; do
        [ ! -e "$config" ] || { [ -r "$config" ] && ! grep -q '[^[:space:]]' "$config"; } || return 1
    done
}
