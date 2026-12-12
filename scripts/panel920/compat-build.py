#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Assemble the independent Android variant from the v0.5 release and patched source."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import zipfile

PACKAGE = 'dev.matepanel.compat'
VERSION_CODE = '10'
VERSION_NAME = '0.5-panel920.10-startup'
OFFICIAL_HASH = '6e5079828526072a94c3fdef3dc7671f366d9bcd2f9b557ef8b2d9fefd0860c8'
NATIVE = 'lib/arm64-v8a/'
CF_OBJECTS_ASSET = 'assets/diagnostics/cfobjects'
NOTICE = """Panel 920, an independent experimental Android build based on iDroid v0.5
Upstream source: https://github.com/tiann/iDroid/tree/v0.5
Upstream git commit: 45d4d3555579f8559c50af30fed0b27c101c5cef
Changes, 2026-12-12: phone GPU probing and per-application rendering,
CPU desktop selection, crash diagnostics, package identity, launcher and boot
art, display channels and independent test signing.
Panel 920 revision 2 retries the recorded libobjc failure with preoptimized
method caches disabled, and reports the fatal guest breakpoint in its startup error.
Revision 3 compares a public CoreFoundation workload on the device's normal
CPU set and a single allowed CPU to qualify a startup scheduling change.
Revision 4 runs that workload from the guest's writable temporary directory
and retries the comparison when revision 3 reported an access error.
Diagnostic exports can include the previous failed boot's kernel log.
Revision 5 can try a full iOS boot on one allowed CPU after the identified
Mate X6 startup failure, and checks the guest's Home Screen result.
Revision 7 reports the same CPU topology across Mach, sysctl and both commpages.
An eligible failed affinity-only trial may be retried once with the corrected counts.
Revision 8 probes thread consistency and selects keyed PACGA emulation on a mismatch.
Revision 9 covers split cache headers and checks bundle dictionaries across guest threads.
Revision 10 resolves early guest traps and reports the first software PACGA execution.
This development build still lacks a guest process container policy provider.
The stock firmware download and installation code is retained from upstream.
The developer of this fork signed this test package independently of upstream.
Full license and component notices are in LICENSE and NOTICES.txt.
"""

def replace(path, old, new):
    data = path.read_text()
    if old not in data:
        raise ValueError(f'Expected value missing in {path}: {old}')
    path.write_text(data.replace(old, new))


def customize(src):
    app = src / 'app'
    java = app / 'src/dev/idroid/panel'
    for path in [*app.rglob('*.java'), *app.rglob('*.xml')]:
        data = path.read_text()
        if 'dev.idroid.panel' in data:
            path.write_text(data.replace('dev.idroid.panel', PACKAGE))
    replace(app / 'AndroidManifest.xml', 'android:label="iDroid"', 'android:label="Panel 920"')
    for path in (app / 'res').glob('values*/strings.xml'):
        chinese = path.parent.name == 'values-zh'
        about = ('Panel 920 是基于 iDroid v0.5 的独立兼容测试版。'
                 if chinese else 'Panel 920 is an independent compatibility build based on iDroid v0.5. ')
        lines = []
        for line in path.read_text().splitlines(keepends=True):
            if 'name="about_trademark"' in line:
                if chinese:
                    line = line.replace('本项目', '上游项目')
            else:
                line = line.replace('iDroid', 'Panel 920')
                if 'name="about_body"' in line:
                    line = line.replace('name="about_body">', 'name="about_body">' + about)
                for key in ('about_site', 'about_source', 'about_releases'):
                    prefix = '上游项目' if chinese else 'Upstream '
                    line = line.replace(f'name="{key}">', f'name="{key}">' + prefix)
            lines.append(line)
        path.write_text(''.join(lines))
    settings = java / 'SettingsActivity.java'
    replace(settings, 'label(head, "iDroid"', 'label(head, "Panel 920"')
    replace(settings, '"- iDroid: "', '"- Panel 920 (based on iDroid v0.5): "')
    # This private test variant has no update feed or public issue tracker.
    for filename, token in [
        ('SetupActivity.java', 'UpdateCheck.onLaunch(this);'),
        ('SettingsActivity.java', 'updateDetail = row(g, getString(R.string.settings_update)'),
        ('SettingsActivity.java', 'if (checking) updateDetail.setText('),
        ('SettingsActivity.java', 'v -> feedback());'),
    ]:
        path = java / filename
        lines = path.read_text().splitlines(keepends=True)
        if sum(token in line for line in lines) != 1:
            raise ValueError(f'Expected unique {token!r} in {path}')
        path.write_text(''.join(line for line in lines if token not in line))
    replace(java / 'LogShare.java', '"idroid-logs-"', '"panel920-logs-"')
    replace(java / 'FirmwareDownload.java', 'archive lacks members iDroid needs', 'archive lacks members Panel 920 needs')
    # The native kernel's default panel port remains the official one, so always pass ours.
    replace(java / 'PanelLink.java', 'int PORT = 27042;', 'int PORT = 28420;')
    replace(java / 'Kernel.java', 'if (override == null && port != PanelLink.PORT)', 'if (override == null)')
    replace(src / 'kernel/display_link.h', '"idroid-display"', '"dev.matepanel.compat.display"')
    replace(app / 'jni/display.c', 'Java_dev_idroid_panel_', 'Java_dev_matepanel_compat_')
    replace(app / 'jni/display.c', 'AttachCurrentThread(g_vm, (void**)&env,', 'AttachCurrentThread(g_vm, &env,')
    shutil.copy2(Path(__file__).with_name('BootAnimation.java'), java / 'BootAnimation.java')
    for mono in (False, True):
        icon = 'ic_launcher_monochrome.xml' if mono else 'ic_launcher_foreground.xml'
        marks = (
            ('#FFFFFFFF' if mono else '#FF52C7D2', 'M35,34 h23 q4,0 4,4 v29 q0,4 -4,4 H35 q-4,0 -4,-4 V38 q0,-4 4,-4 z'),
            ('#FFFFFFFF' if mono else '#FFE7F8FA', 'M48,42 h23 q4,0 4,4 v29 q0,4 -4,4 H48 q-4,0 -4,-4 V46 q0,-4 4,-4 z'),
        )
        paths = '\n'.join(f'  <path android:strokeColor="{c}" android:strokeWidth="3.5" android:pathData="{d}"/>' for c, d in marks)
        (app / 'res/drawable' / icon).write_text(
            '<vector xmlns:android="http://schemas.android.com/apk/res/android" android:width="108dp" '
            'android:height="108dp" android:viewportWidth="108" android:viewportHeight="108">\n' +
            paths + '\n</vector>\n')
    replace(app / 'res/values/colors.xml', '#000000', '#112335')


def run(*args, **kwargs):
    return subprocess.run(list(map(str, args)), check=True, **kwargs)


def digest(data):
    return hashlib.sha256(data).hexdigest()


def software_vm_files(repo, payload):
    kit = repo / 'scripts/panel920/softvm'
    lock = json.loads((kit / 'host-packages.lock.json').read_text())
    members = [m for package in lock['packages'] for m in package['members']]
    native = payload / 'native'
    if {p.name for p in native.iterdir()} != {m['apk_name'] for m in members}:
        raise ValueError('QEMU host directory does not match the pinned Android library set')
    entries = {}
    for member in members:
        path = native / member['apk_name']
        if path.is_symlink() or digest(path.read_bytes()) != member['apk_sha256']:
            raise ValueError(f'QEMU host file differs from the pinned assembly: {path.name}')
        entries[NATIVE + path.name] = path
    guest_manifest = (payload / 'SHA256SUMS').read_text(encoding='ascii')
    sums = []
    for name in ('linux', 'initrd.gz'):
        path = payload / name
        data = path.read_bytes()
        if path.is_symlink() or (name == 'linux' and data[56:60] != b'ARM\x64') or (
                name == 'initrd.gz' and data[:2] != b'\x1f\x8b'):
            raise ValueError(f'Invalid software CPU guest asset: {name}')
        sums.append(f'{digest(data)}  {name}\n')
        entries['assets/softvm/' + name] = path
    if guest_manifest != ''.join(sums):
        raise ValueError('Guest assets differ from the builder manifest')
    entries['assets/softvm/SHA256SUMS'] = payload / 'SHA256SUMS'
    for name in ('HOST-NOTICES.md', 'GUEST-SOURCES.md', 'host-packages.lock.json', 'host-sources.lock.json'):
        entries['assets/softvm/notices/' + name] = kit / name
    entries['assets/softvm/notices/HOST-LICENSES.txt.gz'] = kit / 'licenses/HOST-LICENSES.txt.gz'
    return entries


def build(args):
    if digest(args.official_apk.read_bytes()) != OFFICIAL_HASH:
        raise ValueError('Input does not match the published v0.5 APK digest')
    bt, jar = args.build_tools, args.android_jar
    ndkbin = next((args.ndk / 'toolchains/llvm/prebuilt').iterdir()) / 'bin'
    cc = ndkbin / 'aarch64-linux-android29-clang'
    vm = software_vm_files(args.repo, args.software_vm) if args.software_vm else {}
    version_code = VERSION_CODE
    version_name = VERSION_NAME + ('-softvm' if vm else '')
    with tempfile.TemporaryDirectory(prefix='panel920-') as tmp:
        stage = Path(tmp)
        app = stage / 'app'
        shutil.copytree(args.repo / 'app', app)
        for item in ('tools/display-relay.c', 'kernel/display_link.h'):
            (stage / item).parent.mkdir(exist_ok=True)
            shutil.copy2(args.repo / item, stage / item)
        customize(stage)
        cfobjects = stage / 'cfobjects'
        run(args.repo / 'scripts/panel920/build-cfobjects.sh', cfobjects, 'combined',
            env={**os.environ, 'ANDROID_NDK': str(args.ndk)})
        if not all(token in cfobjects.read_bytes() for token in
                   (b'CFPROBE BUNDLES', b'CFBUNDLE READ SpringBoard', b'CFBUNDLE PASS', b'CFPROBE PASS')):
            raise ValueError('Combined guest workload missing')
        gen, classes, dex = [stage / name for name in ('gen', 'classes', 'dex')]
        for folder in (gen, classes, dex):
            folder.mkdir()
        apk, res = stage / 'base.apk', stage / 'resources.zip'
        run(bt / 'aapt2', 'compile', '--dir', app / 'res', '-o', res)
        run(bt / 'aapt2', 'link', '--debug-mode', '-o', apk, '-I', jar, '--manifest', app / 'AndroidManifest.xml',
            '--java', gen, '--version-code', version_code, '--version-name', version_name, res)
        run('javac', '--release', '8', '-Xlint:-options', '-cp', jar, '-d', classes,
            *sorted((app / 'src').rglob('*.java')), *gen.rglob('*.java'))
        run(bt / 'd8', '--lib', jar, '--min-api', '26', '--output', dex, *sorted(classes.rglob('*.class')))
        panel, relay = stage / 'libidroidpanel.so', stage / 'libidroidrelay.so'
        common = ['-O2', '-Wall', '-Wextra', '-Wl,-z,max-page-size=16384']
        run(cc, *common, '-shared', '-fPIC', '-o', panel, app / 'jni/display.c', '-landroid', '-lnativewindow', '-llog', '-ldl')
        run(cc, *common, '-fPIE', '-pie', '-o', relay, stage / 'tools/display-relay.c')
        exports = run(ndkbin / 'llvm-nm', '-D', panel, capture_output=True, text=True).stdout
        java_src = (app / 'src/dev/idroid/panel/DisplayLink.java').read_text()
        for name in re.findall(r'native\s+\w+\s+(\w+)\(', java_src):
            if f'Java_dev_matepanel_compat_DisplayLink_{name}\n' not in exports:
                raise ValueError(f'Missing JNI implementation for {name}')
        replacements = {panel.name: panel, relay.name: relay, 'libikernel.so': args.kernel}
        for filename, source in [('libreims_vgpu.so', args.gpu_library), ('libreims_vgpu_compile.so', args.compiler)]:
            stripped = stage / filename
            run(ndkbin / 'llvm-strip', '-o', stripped, source)
            replacements[filename] = stripped
        with zipfile.ZipFile(args.official_apk) as seed, zipfile.ZipFile(apk, 'a', compression=zipfile.ZIP_DEFLATED) as target:
            for item in seed.infolist():
                if not item.filename.startswith(('assets/', NATIVE)):
                    continue
                data = seed.read(item)
                if item.filename.startswith(NATIVE) and Path(item.filename).name in replacements:
                    new_data = replacements[Path(item.filename).name].read_bytes()
                    if data == new_data:
                        raise ValueError(f'{item.filename} was expected to change')
                    data = new_data
                target.writestr(item, data)
            target.write(dex / 'classes.dex', 'classes.dex')
            target.write(cfobjects, CF_OBJECTS_ASSET)
            info = NOTICE
            if vm:
                info += ('This build includes the optional Mate X6 software CPU backend.\n'
                         'The 24B156 reference stopped during container policy initialization.\n'
                         'See softvm/notices in this APK for its component sources.\n')
            target.writestr('assets/COMPAT-BUILD.txt', info)
            target.write(args.repo / 'TRADEMARKS.md', 'assets/TRADEMARKS.md')
            for name, path in vm.items():
                target.write(path, name)
        aligned = stage / 'aligned.apk'
        run(bt / 'zipalign', '-P', '16', '-f', '4', apk, aligned)
        run(bt / 'apksigner', 'sign', '--ks', args.keystore, '--ks-pass', 'env:PANEL920_STOREPASS',
            '--ks-key-alias', args.key_alias, '--v4-signing-enabled', 'false', '--out', args.out, aligned)
        run(bt / 'apksigner', 'verify', '--verbose', '--print-certs', args.out)
        run(bt / 'zipalign', '-c', '-P', '16', '4', args.out)
        badge = run(bt / 'aapt2', 'dump', 'badging', args.out, capture_output=True, text=True).stdout
        identity = f"package: name='{PACKAGE}' versionCode='{version_code}' versionName='{version_name}'"
        for required in [identity, "application-label:'Panel 920'", "native-code: 'arm64-v8a'"]:
            if required not in badge:
                raise ValueError(f'Invalid APK metadata: {required!r}')
        resources = run(bt / 'aapt2', 'dump', 'resources', args.out, capture_output=True, text=True).stdout
        for resource in ('string/gpu_check_only', 'string/gpu_phone_apps', 'string/init_breakpoint',
                         'string/cf_ui_inconclusive'):
            if resource not in resources:
                raise ValueError(f'Compatibility resource missing: {resource}')
        # Verify the signed archive against the seed, not just the staging directory.
        with zipfile.ZipFile(args.official_apk) as seed, zipfile.ZipFile(args.out) as final:
            if final.testzip() is not None or len(set(final.namelist())) != len(final.namelist()):
                raise ValueError('Archive integrity check failed')
            for name in seed.namelist():
                if name.startswith(('assets/', NATIVE)):
                    expected = replacements.get(name[len(NATIVE):]) if name.startswith(NATIVE) else None
                    content = expected.read_bytes() if expected is not None else seed.read(name)
                    if final.read(name) != content:
                        raise ValueError(f'Unexpected packaged content: {name}')
            if final.read(CF_OBJECTS_ASSET) != cfobjects.read_bytes():
                raise ValueError('Packaged CoreFoundation workload differs from the built program')
            for name, path in vm.items():
                if final.read(name) != path.read_bytes():
                    raise ValueError(f'Software CPU payload mismatch: {name}')
            code = final.read('classes.dex')
            if vm:
                for marker in (b'Ldev/matepanel/compat/SoftVm;', b'Ldev/matepanel/compat/SoftVmRequest;',
                               b'softvm-test.request', b'libpanelqemu.so',
                               b'restrict=on,hostfwd=tcp:127.0.0.1:', b'-10.0.2.15:24681'):
                    if marker not in code:
                        raise ValueError(f'Expected software CPU code missing from DEX: {marker!r}')
            for marker in (b'Ldev/matepanel/compat/MainActivity;', b'@dev.matepanel.compat.gpu',
                           b'phone-apps', b'gpu-host: trying phone apps-only profile on the system driver',
                           b'OBJC_DISABLE_PREOPTIMIZED_CACHES=YES',
                           b'diagnostics/cfobjects', b'CFBUNDLE READ SpringBoard', b'--single-cpu',
                           b'result=single-cpu-qualified',
                           b'storageFixHost', b'Result: comparison unavailable (AccessDeniedException).',
                           b'/private/var/tmp/', b'panel920-cfobjects-', b'create-fixture', b'copy-fixture',
                           b'ikernel-previous-failed-boot.log', b'.failed-boot-',
                           b'ICL-AL20', b'mate-x6-system-boot', b'panel920: Mate X6 whole-system CPU trial ',
                           b'topologyVersion', b'ikernel: guest CPUs logical=1 physical=1',
                           b'--try-single-cpu', b'ikernel: PACGA backend=software',
                           b'ikernel: fatal guest breakpoint (/sbin/launchd pid 1): '):
                if marker not in code:
                    raise ValueError(f'Expected compatibility code missing from DEX: {marker!r}')
            if b'/usr/local/libexec/panel920/cfobjects' in code:
                raise ValueError('DEX still uses the old guest system path for the CoreFoundation workload')
            kernel = final.read(NATIVE + 'libikernel.so')
            for marker in (b'ikernel: fatal guest breakpoint (', b'ikernel: host CPU affinity set to ',
                           b'ikernel: guest CPUs logical=%d physical=%d', b'--try-single-cpu',
                           b'ikernel: PACGA backend=%s', b'ikernel: PACGA cache sites=%zu',
                           b'ikernel: PACGA CoreFoundation executed', b'ikernel: PACGA first execution=%s',
                           b'  guest frame %d: %s+0x%llx'):
                if marker not in kernel:
                    raise ValueError(f'Expected kernel feature missing: {marker!r}')
        print(f'{digest(args.out.read_bytes())}  {args.out.name}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('repo', 'official-apk', 'kernel', 'gpu-library', 'compiler', 'android-jar', 'build-tools', 'ndk', 'keystore', 'out'):
        parser.add_argument('--' + name, required=True, type=lambda x: Path(x).resolve())
    parser.add_argument('--key-alias', default='panel920')
    parser.add_argument('--software-vm', type=lambda p: Path(p).resolve(),
                        help='include a locally built experimental guest and QEMU host payload')
    build(parser.parse_args())


if __name__ == '__main__':
    main()
