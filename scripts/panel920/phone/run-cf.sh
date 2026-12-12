#!/system/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Called by run-as in this debuggable app's home. Only the fixed status vocabulary
# below is returned. No raw guest log, device serial or installed path is exported.
set -u
umask 077
export LC_ALL=C
fail() { echo "MX6CF error=$1"; exit 2; }
id=$1
case "$id" in *[!0-9a-f]*) fail nonce ;; esac
[ "${#id}" -eq 32 ] || fail nonce
home=$(pwd -P) || fail home
case "$home" in */dev.matepanel.compat) ;; *) fail home ;; esac
root="$home/files/root"
work="$home/files/mx6cf-$id"
guest="/private/var/tmp/mx6cf-$id.macho"
for dir in "$home/files" "$work" "$root" "$root/private" "$root/private/var" "$root/private/var/tmp"; do
    [ -d "$dir" ] && [ ! -L "$dir" ] || fail directory
done
for file in "$work/ikernel-cf" "$work/cfbundles" "$root/sbin/launchd" \
            "$root/System/Library/CoreServices/SystemVersion.plist"; do
    [ -f "$file" ] && [ -r "$file" ] || fail files
done
[ -x "$work/ikernel-cf" ] || fail permissions
command -v timeout >/dev/null || fail timeout-command
scratch="$work/scratch"
mkdir "$scratch" || fail scratch
fixture=0
cleanup() {
    clean=0
    cd "$home" || return 1
    if [ "$fixture" = 1 ]; then
        rm -f "$root$guest" || { echo 'MX6CF cleanup=fixture-failed'; clean=1; }
    fi
    # This new private directory is the only subtree owned by this invocation.
    rm -rf "$scratch" || { echo 'MX6CF cleanup=scratch-failed'; clean=1; }
    return "$clean"
}
trap cleanup EXIT
trap 'exit 130' HUP INT TERM
[ ! -e "$root$guest" ] && [ ! -L "$root$guest" ] || fail collision
# Exclusive creation in the Data volume. Never write to the installed system tree.
(set -C; : > "$root$guest") || fail create
fixture=1
cat "$work/cfbundles" > "$root$guest" || fail copy
cmp -s "$work/cfbundles" "$root$guest" || fail compare
echo 'MX6CF fixture=ready'
expected='CFBUNDLE START
CFBUNDLE CREATE CoreFoundation
CFBUNDLE READ CoreFoundation
CFBUNDLE CREATE Foundation
CFBUNDLE CREATE SpringBoard
CFBUNDLE READ Foundation
CFBUNDLE READ SpringBoard
CFBUNDLE PASS'
trial() {
    label=$1
    binary=$2
    limit=$3
    dir="$scratch/$label"
    mkdir "$dir" || fail trial-directory
    trace="$dir/trace"
    (
        cd "$dir" || exit 125
        timeout -s KILL "$limit" "$binary" --root "$root" --scratch "$dir" \
            --panel-port 0 --log missing -e OBJC_DISABLE_PREOPTIMIZED_CACHES=YES "$guest" </dev/null
    ) >"$trace" 2>&1
    result=$?
    echo "MX6CF $label exit=$result"
    # Only allow literal stages, enumerated states and decimal counts.
    grep -aE '^(ikernel: PACGA (probe status=(absent|coherent|mismatch|unavailable) format=(ok|mismatch|untested) repeat=(ok|mismatch|untested) cross_thread=(ok|mismatch|untested)|backend=(software|native)|cache sites=[0-9]+|CoreFoundation (images=[0-9]+ sites=[0-9]+|executed))|guest policy evaluator unavailable: (AMFI|Sandbox) call [0-9]+|CFBUNDLE (START|PASS|(CREATE|READ) (CoreFoundation|Foundation|SpringBoard)))$' "$trace" \
        | head -n 40 | while IFS= read -r line; do echo "MX6CF $label $line"; done
    if [ "$label" = new ]; then
        coverage=unobserved
        if grep -aFxq 'ikernel: PACGA backend=native' "$trace"; then
            coverage=native
        elif grep -aFxq 'ikernel: PACGA backend=software' "$trace" &&
             grep -aEq '^ikernel: PACGA CoreFoundation images=[1-9][0-9]* sites=[1-9][0-9]*$' "$trace"; then
            coverage=loaded-only
            if grep -aFxq 'ikernel: PACGA CoreFoundation executed' "$trace"; then
                coverage=software-executed
            fi
        fi
        echo "MX6CF new coverage=$coverage"
    fi
    stages=$(grep -a '^CFBUNDLE ' "$trace" | head -n 9)
    if grep -aFq 'CoreFoundation+0xc9ac, BRK #0xc470' "$trace"; then
        issue=original-breakpoint
    elif grep -aFq 'sandbox_get_container_expected() failed' "$trace"; then
        issue=container-query
    elif grep -aFq 'ikernel: fatal guest breakpoint' "$trace"; then
        issue=other-breakpoint
    elif grep -aFq 'ikernel: abort_with_payload' "$trace"; then
        issue=guest-abort
    elif grep -aFq 'ikernel: cannot load' "$trace"; then
        issue=load
    elif grep -aEq '^(cache dir |no shared cache at |open .*dyld_shared_cache_arm64e)' "$trace"; then
        issue=cache-unavailable
    elif grep -aFq "ikernel: the host's seccomp filter rejects system call" "$trace"; then
        issue=host-permission
    elif grep -aFq 'invalid instruction section for guest PACGA' "$trace"; then
        issue=code-range
    elif grep -aFq 'ikernel: fatal:' "$trace"; then
        issue=kernel
    elif [ "$result" -eq 124 ] || [ "$result" -eq 137 ]; then
        issue=timeout-or-kill
    elif [ "$result" -eq 126 ] || [ "$result" -eq 127 ]; then
        issue=execute
    elif [ "$result" -ne 0 ]; then
        issue=nonzero
    elif [ "$stages" != "$expected" ]; then
        issue=incomplete
    elif [ "$label" = new ] && ! grep -aEq '^ikernel: PACGA backend=(native|software)$' "$trace"; then
        issue=no-backend
    else
        echo "MX6CF $label bundles=ok"
        return 0
    fi
    echo "MX6CF $label issue=$issue"
    return 1
}
ok=0
trial new "$work/ikernel-cf" 60 && ok=1
# The optional control uses only the already-installed revision 4 executable.
# Some Android profiles cannot resolve the package path from run-as.
apk=$(timeout 3 pm path dev.matepanel.compat 2>/dev/null | head -n 1)
old=
case "$apk" in
    package:/data/app/*/base.apk)
        base=${apk#package:}
        old=${base%/base.apk}/lib/arm64/libikernel.so ;;
esac
if [ -n "$old" ] && [ -x "$old" ] &&
    [ "$(sha256sum "$old" | cut -c 1-64)" = 8a435a0e289b9f40bf085bbba17cc57a184f5235bfef1bcfc259eb7103686e05 ]; then
    trial installed4 "$old" 25 || :
else
    echo 'MX6CF installed4 control=unavailable'
fi
trap - EXIT
cleanup || fail cleanup
[ "$ok" = 1 ] || exit 1
echo 'MX6CF PASS'
exit 0
