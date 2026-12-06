# WSA NFC Catcher

A minimal x86_64 Zygisk module for debugging NFC startup in Windows Subsystem for Android (WSA).

## Objective

Catch the `com.android.nfc` process in Zygisk's `preAppSpecialize()`, before app specialization and before NFC JNI initialization runs. When armed, the module records the child PID in logcat and sends that child `SIGSTOP`. Attach LLDB to the stopped child, install breakpoints, then resume it.

The specific investigation target is the mode argument passed to:

- `NFA_Partial_Init` (ELF offset `0x13f760`)
- invalid-mode branch (ELF offset `0x13f844`)

The disassembly of the current WSA library showed that `NFA_Partial_Init` accepts mode **2** or **3**; mode **1** reaches the `Unknown Mode!` branch. The purpose of this catcher is to capture the caller and the actual argument so we can find and correct the source that supplies mode 1, ultimately making initialization use mode 2 or 3 for the correct reason. It does not blindly rewrite the argument.

## Safety model

- Only the exact process name `com.android.nfc` is targeted.
- Catching is **disarmed by default**.
- Create `/data/local/tmp/wsa-nfc-catcher.arm` to arm it.
- Remove that file to disarm it for future launches.
- When armed, the NFC child intentionally remains stopped until a debugger attaches and resumes it.
- If LLDB is not attached, NFC will remain stopped. Remove the arm file and kill the stopped NFC process to let Android recreate it without interception.

## Build

GitHub Actions builds only the small Zygisk shared library with the Android NDK (x86_64 target) and packages a Magisk module ZIP. No Android platform build or WSA source build is required.

Run the **Build Magisk module** workflow manually or push a version tag. Download the `wsa-nfc-catcher` artifact from the workflow run.

## Install and use

1. Install the ZIP in Magisk and ensure Zygisk is enabled.
2. Reboot WSA so Zygisk loads the module into Zygote.
3. Arm interception either from the Magisk module's **Action** button or directly:

   ```sh
   touch /data/local/tmp/wsa-nfc-catcher.arm
   ```

   The module's `sepolicy.rule` grants Zygote read-only access to this marker. The Magisk Action button toggles the same marker.

4. Restart NFC's process:

   ```sh
   am force-stop com.android.nfc
   ```

5. Find the caught PID in logcat:

   ```sh
   logcat -d -s WsaNfcCatcher
   pidof com.android.nfc
   ```

6. To minimize the startup timeout, run the included PowerShell watcher before force-stopping NFC:

   ```powershell
   .\scripts\catch-nfc.ps1 -AdbPath "F:\hack\new\platform-tools\adb.exe"
   ```

   In another PowerShell window, run `adb shell am force-stop com.android.nfc`. The watcher sees the catcher log, extracts the PID, and starts device-side `lldb-server` automatically. Then connect host LLDB with `gdb-remote 127.0.0.1:5039`. The process is stopped before specialization, so ActivityManager may time out if it remains stopped too long. Set breakpoints before continuing the child.
7. Disarm after the investigation:

   ```sh
   rm -f /data/local/tmp/wsa-nfc-catcher.arm
   ```

The module deliberately does not bundle LLDB or change NFC's mode argument. The debugger setup and mode correction will be developed from the captured call stack and register values.

## Compatibility

- Magisk with Zygisk enabled
- Android app process ABI: x86_64
- WSA's NFC process name: `com.android.nfc`
