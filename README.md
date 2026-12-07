# WSA NFC Mode Override + Routing Probe

A minimal x86_64 Zygisk module for Windows Subsystem for Android (WSA). It preserves the proven default partial-initialization mode override (`1` to `2`) and adds a read-only probe of the routing wait/notification code in the same mapped library.

## What it changes

The target library is:

```text
/apex/com.android.nfcservices/lib64/libnfc_nci_jni.so
```

The module waits for that exact library to appear in the NFC process memory map, finds its writable `.data` mapping, and changes the 32-bit global at ELF virtual address/file offset `0x247638`:

- Expected original value: `1`
- Override value: `2`

It verifies the mapping, writable permissions, original value, and read-back value before reporting success. If the value is unexpected or the mapping is not writable, it refuses to write. The mode-2 write is unchanged from the `Override` branch.

After the mode write succeeds, the worker logs 16 bytes at the analyzed `disableRoutingToHost()` wait call sites and selected `nfaEeCallback()` notification sites. Each address is checked against `/proc/self/maps` for an executable mapping before it is read. This probe is strictly read-only: it does not patch instructions, condition variables, routing state, or callbacks. Its purpose is to verify the runtime code layout before choosing a narrowly guarded routing fix.

This is an in-memory patch. It is applied again whenever a new `com.android.nfc` process starts.

## Logging

All status messages use the Android logcat tag:

```text
WsaNfcOverride
```

Look for `ROUTING-PROBE` lines for the routing diagnostics. They include the ELF offset, runtime address, and 16 bytes of code in hexadecimal. If an offset is not inside an executable mapping, the module logs that fact and does not read it.

From the repository root, stream the logs with:

```powershell
.\scripts\watch-override.ps1 -AdbPath "F:\hack\new\platform-tools\adb.exe"
```

Or run ADB directly:

```powershell
.\adb logcat -v time -s WsaNfcOverride
```

Important messages include:

- `Zygisk module loaded`
- `Matched target process com.android.nfc`
- `Mode override worker started`
- `Found NFC JNI library ... current=1`
- `SUCCESS: changed NFC partial-init default from 1 to 2`
- `Refusing to patch unexpected mode value`
- `Timed out ... mode was not changed`

## Build

GitHub Actions builds the Zygisk x86_64 shared library with Android NDK 27.2.12479018 and packages the Magisk module ZIP.

Run the repository's Android NDK build workflow manually from the `RoutingProbe` branch, or push a version tag. Download the `wsa-nfc-override` artifact from the workflow run.

The equivalent local build commands are:

```sh
make clean
make package verify NDK_HOME="$ANDROID_HOME/ndk/27.2.12479018"
```

The resulting ZIP is `dist/wsa-nfc-override.zip`.

## Install and test

1. Ensure Zygisk is enabled in Magisk.
2. Install `wsa-nfc-override.zip` in Magisk.
3. Reboot WSA so Zygisk loads the module into Zygote.
4. Start the log watcher shown above.
5. Restart NFC:

   ```powershell
   .\adb shell am force-stop com.android.nfc
   ```

6. Watch for the `SUCCESS` message. It includes the NFC PID and patched address.

The module runs in the target process after specialization. It does not require `nsenter`, a service-script bind mount, or changes to the APEX mount namespace.

## Safety and scope

- Only the exact process name `com.android.nfc` is targeted.
- Only the 32-bit global at offset `0x247638` is written.
- Routing diagnostics read code bytes only after verifying that each range is executable; they do not write to executable memory.
- The write is attempted only when the global still contains `1`; an existing `2` is accepted without another write, and any other value is rejected.
- The mapped `.data` segment must be writable and contain the complete target DWORD.
- The worker gives up after 120 seconds and logs a timeout.
- The original library on disk and the signed NFC APEX remain unchanged.

## Compatibility

- WSA x86_64
- Magisk with Zygisk enabled
- NFC process: `com.android.nfc`
- NFC JNI library: `libnfc_nci_jni.so`
