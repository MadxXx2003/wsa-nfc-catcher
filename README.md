# ET Runtime Inspector

A read-only x86_64 Zygisk diagnostic module for investigating the My e& Android app in WSA.

## Scope

The module targets only the exact process name `com.etisalat` and its colon-suffixed child processes (for example, `com.etisalat:remote`). It does not match other packages such as `com.etisalat.flous`.

After app specialization, it records:

- The process name, PID, process pointer width, kernel-reported machine, and `AT_PLATFORM`.
- Values visible from inside the app process for selected product, build, Android version, ABI, and native-bridge system properties.
- New `/proc/self/maps` entries for `libhoudini` and `libJNI_OPT_v105.so` during a 120-second observation window.

The module only reads system properties and its own process memory map. It does not change properties, spoof a device identity or ABI, hook app functions, alter attestation, stop/kill processes, or modify other apps. It does not attempt to bypass app security or integrity checks.

## Build

GitHub Actions builds the Zygisk shared library for Android x86_64 using Android NDK 27.2.12479018 and packages a Magisk ZIP.

The workflow runs on pushes to `main` and `et-spoofer`, version tags, pull requests, and manual dispatch. Download the `et-runtime-inspector` artifact from the successful workflow run.

To build locally:

```sh
make package verify NDK_HOME="$ANDROID_HOME/ndk/27.2.12479018"
```

## Install and collect logs

1. Install `et-runtime-inspector.zip` in Magisk and ensure Zygisk is enabled.
2. Reboot WSA so Zygisk loads the module into Zygote.
3. Clear old entries and start a filtered log capture in PowerShell:

   ```powershell
   .\adb logcat -c
   .\adb logcat -v threadtime -s EtRuntimeInspector
   ```

4. Launch My e& normally. The module logs a startup snapshot and then watches relevant native-library mappings for up to 120 seconds.

You can save a capture from PowerShell with:

```powershell
.\adb logcat -d -v threadtime -s EtRuntimeInspector |
    Out-File -Encoding utf8 .\et-runtime-inspector.log
```

## Log interpretation

- `START` marks the target process and reports whether it is a 32-bit or 64-bit process.
- `property` entries show the values exposed inside that process, not necessarily every system-wide property.
- `native_mapping` entries are raw mapping lines for Houdini and the target JNI library. Multiple entries may describe different segments of one ELF mapping.
- `MAP_WATCH_END` marks the end of the 120-second observation window.

## Compatibility

- Magisk with Zygisk enabled
- WSA Android x86_64 image
- My e& package: `com.etisalat`
