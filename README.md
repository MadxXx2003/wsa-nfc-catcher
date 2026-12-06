# WSA NFC Catcher

A minimal x86_64 Zygisk module for debugging NFC startup in Windows Subsystem for Android (WSA).

## Objective

The module catches the exact `com.android.nfc` process in Zygisk's `preAppSpecialize()`, before app specialization and before NFC JNI initialization. It logs the child PID and immediately sends that child `SIGSTOP`.

The investigation targets:

- `NFA_Partial_Init` (ELF offset `0x13f760`)
- invalid-mode branch (ELF offset `0x13f844`)

The current WSA library disassembly shows that `NFA_Partial_Init` accepts mode **2** or **3**; mode **1** reaches the `Unknown Mode!` branch. The catcher does not rewrite the argument: its purpose is to let LLDB capture the caller and actual argument so the source of mode 1 can be identified.

## Catch behavior

- Every launch of the exact process name `com.android.nfc` is stopped automatically.
- There is no arm marker, toggle, Magisk Action button, or marker-file SELinux policy.
- Other process names are not stopped.
- The NFC child remains stopped until LLDB attaches to its PID and resumes it. If no debugger resumes it, NFC startup cannot proceed.

## Build

GitHub Actions builds the Zygisk shared library with the Android NDK (x86_64 target) and packages a Magisk module ZIP.

Run the **Build Magisk module** workflow manually or push a version tag. Download the `wsa-nfc-catcher` artifact from the workflow run.

## Install and use

1. Install the ZIP in Magisk and ensure Zygisk is enabled.
2. Reboot WSA so Zygisk loads the updated module into Zygote.
3. Start the PowerShell watcher before restarting NFC:

   ```powershell
   .\scripts\catch-nfc.ps1 -AdbPath "F:\hack\new\platform-tools\adb.exe"
   ```

4. In another PowerShell window, restart NFC:

   ```powershell
   .\adb shell am force-stop com.android.nfc
   ```

5. The module logs `CAUGHT com.android.nfc pid=<PID>` and stops that child before specialization. The watcher extracts the PID and starts device-side `lldb-server` automatically.
6. Connect host LLDB:

   ```
   gdb-remote 127.0.0.1:5039
   ```

   Set the required breakpoints, then continue the process from LLDB.

The watcher should be active before every NFC restart. Since catching is unconditional, restarting NFC while the watcher/debugger is not ready will still stop the new process.

## Compatibility

- Magisk with Zygisk enabled
- Android app process ABI: x86_64
- WSA NFC process name: `com.android.nfc`
