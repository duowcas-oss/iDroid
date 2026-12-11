# Only inspect the fixed Panel 920 package on the ADB transport selected by the Windows launcher.
pkg=dev.matepanel.compat
finish() { printf 'RESULT %s\n' "$1"; exit 1; }
[ "$(getprop ro.product.model)" = ICL-AL20 ] || finish WRONG_DEVICE
case "$(getprop ro.product.manufacturer)" in HUAWEI|Huawei|huawei) ;; *) finish WRONG_DEVICE ;; esac
user=$(am get-current-user 2>/dev/null) || finish PRIVATE_STATE_UNAVAILABLE
case "$user" in ''|*[!0-9]*) finish PRIVATE_STATE_UNAVAILABLE ;; esac
app() {
    if [ "$user" = 0 ]; then run-as "$pkg" "$@"; else run-as "$pkg" --user "$user" "$@"; fi
}
info=$(dumpsys package "$pkg" 2>/dev/null) || finish APP_MISMATCH
code=$(printf '%s\n' "$info" | sed -n 's/^[[:space:]]*versionCode=\([0-9][0-9]*\).*/\1/p' | head -1)
name=$(printf '%s\n' "$info" | sed -n 's/^[[:space:]]*versionName=//p' | head -1)
installed_hash() {
    base=$(pm path --user "$user" "$pkg" 2>/dev/null | sed -n 's/^package:\(.*\/base\.apk\)$/\1/p')
    case "$base" in *'
'*) return 1 ;; /data/app/*/base.apk) ;; *) return 1 ;; esac
    line=$(app sha256sum "$base" 2>/dev/null) || return 1
    digest=${line%% *}
    [ "${#digest}" = 64 ] || return 1
    printf '%s\n' "$digest"
}
