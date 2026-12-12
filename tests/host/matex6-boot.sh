#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Exercise the app's real scheduling trial planner using the JDK, without Android or guest firmware.
set -eu
cd "$(dirname "$0")/../.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$work"/classes "$work"/android/content "$work"/android/os "$work"/android/util

cat >"$work/android/content/Context.java" <<'JAVA'
package android.content;
import java.util.HashMap;
public class Context {
    public static final int MODE_PRIVATE = 0;
    private final HashMap<String, SharedPreferences> stores = new HashMap<>();
    public SharedPreferences getSharedPreferences(String name, int mode) {
        return stores.computeIfAbsent(name, k -> new SharedPreferences());
    }
}
JAVA
cat >"$work/android/content/SharedPreferences.java" <<'JAVA'
package android.content;
import java.util.HashMap;
public class SharedPreferences {
    private final HashMap<String, Object> data = new HashMap<>();
    public boolean writable = true;
    public String getString(String key, String fallback) { return (String) data.getOrDefault(key, fallback); }
    public int getInt(String key, int fallback) { return (int) data.getOrDefault(key, fallback); }
    public Editor edit() { return new Editor(); }
    public class Editor {
        private final HashMap<String, Object> pending = new HashMap<>(data);
        public Editor putInt(String key, int value) { pending.put(key, value); return this; }
        public Editor putString(String key, String value) { pending.put(key, value); return this; }
        public Editor remove(String key) { pending.remove(key); return this; }
        public boolean commit() {
            if (!writable) return false;
            data.clear();
            data.putAll(pending);
            return true;
        }
    }
}
JAVA
cat >"$work/android/os/Build.java" <<'JAVA'
package android.os;
public class Build {
    public static String MANUFACTURER = "HUAWEI", MODEL = "ICL-AL20", FINGERPRINT = "test-build";
}
JAVA
cat >"$work/android/util/Log.java" <<'JAVA'
package android.util;
public class Log {
    public static int w(String tag, String message, Throwable cause) { return 0; }
}
JAVA
java -m jdk.compiler/com.sun.tools.javac.Main -source 8 -target 8 -Xlint:-options -d "$work/classes" \
    "$work"/android/*/*.java app/src/dev/idroid/panel/MateX6Boot.java tests/host/MateX6BootTest.java
java -cp "$work/classes" dev.idroid.panel.MateX6BootTest "$work"
