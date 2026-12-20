#!/usr/bin/env python3
"""Run Nordic's real Android DFU service selector on a host JVM with a fake GATT table."""

import argparse
import os
from pathlib import Path
import subprocess
import tempfile
from zipfile import ZipFile


# Only Android platform objects and the service lifecycle are stubbed.
# Provider, protocol implementations and UUIDs come from the supplied AAR.
SOURCES = {
    "android.content.Context": "public class Context {}",
    "android.content.Intent": """
        public class Intent {
            public boolean hasExtra(String name) { return name.endsWith("PRN_ENABLED"); }
            public boolean getBooleanExtra(String name, boolean fallback) { return fallback; }
            public int getIntExtra(String name, int fallback) { return fallback; }
        }""",
    "android.content.SharedPreferences": """
        public interface SharedPreferences { boolean getBoolean(String name, boolean fallback); }""",
    "android.preference.PreferenceManager": """
        public class PreferenceManager {
            public static android.content.SharedPreferences getDefaultSharedPreferences(android.content.Context c) {
                return (name, fallback) -> fallback;
            }
        }""",
    "android.os.Build": "public class Build { public static class VERSION { public static int SDK_INT = 33; } }",
    "android.util.Log": "public class Log { public static int w(String tag, String message) { throw new AssertionError(message); } }",
    "android.bluetooth.BluetoothGattCallback": """
        public class BluetoothGattCallback {
            public void onCharacteristicRead(BluetoothGatt g, BluetoothGattCharacteristic c, byte[] v, int status) {}
        }""",
    "android.bluetooth.BluetoothGattDescriptor": "public class BluetoothGattDescriptor {}",
    "android.bluetooth.BluetoothGattCharacteristic": """
        public class BluetoothGattCharacteristic {
            private final java.util.UUID id;
            BluetoothGattCharacteristic(java.util.UUID id) { this.id = id; }
            public java.util.UUID getUuid() { return id; }
            public BluetoothGattDescriptor getDescriptor(java.util.UUID id) {
                return id.toString().equals("00002902-0000-1000-8000-00805f9b34fb")
                    ? new BluetoothGattDescriptor() : null;
            }
        }""",
    "android.bluetooth.BluetoothGattService": """
        public class BluetoothGattService {
            private final boolean secure;
            BluetoothGattService(boolean secure) { this.secure = secure; }
            public BluetoothGattCharacteristic getCharacteristic(java.util.UUID id) {
                String pattern = secure ? "8ec9000[12]-f315-4f60-9fb8-838830daea50"
                                        : "0000153[124]-1212-efde-1523-785feabcd123";
                return id.toString().matches(pattern) ? new BluetoothGattCharacteristic(id) : null;
            }
        }""",
    "android.bluetooth.BluetoothGatt": """
        public class BluetoothGatt {
            public boolean legacyOnly;
            public java.util.function.Consumer<BluetoothGattCharacteristic> onRead;
            public boolean readCharacteristic(BluetoothGattCharacteristic c) {
                onRead.accept(c);
                return true;
            }
            public java.util.List<BluetoothGattService> getServices() {
                // GAP, GATT, Legacy DFU, Device Information and optionally Secure DFU.
                return java.util.Collections.nCopies(legacyOnly ? 4 : 5, new BluetoothGattService(false));
            }
            public BluetoothGattService getService(java.util.UUID id) {
                switch (id.toString()) {
                    case "0000fe59-0000-1000-8000-00805f9b34fb": return legacyOnly ? null : new BluetoothGattService(true);
                    case "00001530-1212-efde-1523-785feabcd123": return new BluetoothGattService(false);
                    default: return null;
                }
            }
        }""",
    "no.nordicsemi.android.dfu.DfuBaseService": """
        public class DfuBaseService extends android.content.Context {
            public static boolean DEBUG = false;
            DfuProgressInfo mProgressInfo = new DfuProgressInfo(() -> {});
            void sendLogBroadcast(int level, String message) {}
        }""",
    "no.nordicsemi.android.dfu.CheckChoice": """
        public class CheckChoice {
            public static void main(String[] args) throws Exception {
                var intent = new android.content.Intent();
                var service = new DfuBaseService();
                var gatt = new android.bluetooth.BluetoothGatt();
                if (!new LegacyDfuImpl(intent, service).isClientCompatible(intent, gatt))
                    throw new AssertionError("Legacy service not recognized");
                var selected = new DfuServiceProvider().getServiceImpl(intent, service, gatt);
                if (!(selected instanceof SecureDfuImpl)) throw new AssertionError(selected);
                System.out.println("Both DFU services recognized. Android selected Secure DFU.");
                gatt.legacyOnly = true;
                var provider = new DfuServiceProvider();
                // The installed Legacy bootloader reports DFU revision 0.8.
                gatt.onRead = c -> provider.getGattCallback().onCharacteristicRead(gatt, c, new byte[]{8,0}, 0);
                selected = provider.getServiceImpl(intent, service, gatt);
                if (!(selected instanceof LegacyDfuImpl)) throw new AssertionError(selected);
                System.out.println("Legacy-only GATT table. Android selected Legacy DFU.");
                if (args.length == 1) {
                    try (var file = new java.io.FileInputStream(args[0]);
                         var archive = new no.nordicsemi.android.dfu.internal.ArchiveInputStream(file, 0, 0)) {
                        if (archive.getContentType() != 4 || archive.applicationImageSize() == 0 ||
                            archive.getApplicationInit() == null || archive.getApplicationInit().length == 0)
                            throw new AssertionError("Expected an application and init packet");
                        System.out.println("Nordic parsed " + archive.applicationImageSize() + " application bytes.");
                    }
                }
            }
        }""",
}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--aar", required=True, type=Path)
    parser.add_argument("--android-jar", required=True, type=Path)
    parser.add_argument("--zip", type=Path, help="also check a Secure application ZIP exported by the flasher")
    parser.add_argument("--gson", type=Path, help="Gson jar for the Android archive parser")
    args = parser.parse_args()
    if args.zip and not args.gson:
        parser.error("--zip requires --gson")
    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp)
        with ZipFile(args.aar) as aar:
            aar.extract("classes.jar", root)
        paths = []
        for name, source in SOURCES.items():
            path = root.joinpath(*name.split(".")).with_suffix(".java")
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text("package " + name.rsplit(".", 1)[0] + ";\n" + source)
            paths.append(path)
        cp = os.pathsep.join([temp, str(root / "classes.jar"), str(args.android_jar.resolve())])
        if args.gson:
            cp += os.pathsep + str(args.gson.resolve())
        subprocess.run(["javac", "-cp", cp, "-d", root, *paths], check=True)
        # Android resolves relative ZIP entry names from the filesystem root.
        archive = [args.zip.resolve()] if args.zip else []
        subprocess.run(["java", "-Duser.dir=/", "-cp", cp, "no.nordicsemi.android.dfu.CheckChoice", *archive], check=True)


if __name__ == "__main__":
    main()
