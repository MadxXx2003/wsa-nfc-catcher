# WSA NFC Catcher

A minimal x86_64 Zygisk module for debugging NFC startup in Windows Subsystem for Android (WSA).

## Objective

The module targets only the exact com.android.nfc process. It does not stop the child during preAppSpecialize(): Android must first complete app specialization and allow the process to attach to ActivityManager.

After specialization, a detached watcher thread polls /proc/self/maps for libnfc_nci_jni.so. As soon as that library appears in the NFC process mappings, the watcher logs the PID and sends the process SIGSTOP. This gives LLDB a stable process to attach to without causing ActivityManager's process-start timeout.

The investigation targets:

- NFA_Partial_Init (ELF offset 0x13f760)
- invalid-mode branch (ELF offset 0x13f844)

The catcher does not rewrite the init mode. Its purpose is to let LLDB inspect the caller and actual argument.

## Catch behavior

- Every launch of the exact process name com.android.nfc is watched automatically.
- The process is allowed to complete specialization and its ActivityManager attach before it is stopped.
- The stop occurs when libnfc_nci_jni.so first appears in /proc/self/maps.
- There is no arm marker, toggle, Magisk Action button, or marker-file SELinux policy.
- Other process names are not stopped.
- The watcher gives up after 120 seconds if the library is never mapped.
- The process remains stopped until LLDB attaches and resumes it.

The library mapping is an early, useful breakpoint window; it is not a guarantee that JNI_OnLoad has not begun. The target function NFA_Partial_Init is expected to be called later during NFC initialization, so set its breakpoint before continuing.

## Build

GitHub Actions builds the Zygisk shared library with the Android NDK (x86_64 target) and packages a Magisk module ZIP.

Run the Build Magisk module workflow manually or push a version tag. Download the wsa-nfc-catcher artifact from the workflow run.

## Install and use

1. Install the ZIP in Magisk and ensure Zygisk is enabled.
2. Reboot WSA so Zygisk loads the updated module into Zygote.
3. Start the PowerShell watcher before restarting NFC:

   powershell
   .\scripts\catch-nfc.ps1 -AdbPath "F:\hack\new\platform-tools\adb.exe"

4. In another PowerShell window, restart NFC:

   .\adb shell am force-stop com.android.nfc

5. The module logs CAUGHT com.android.nfc pid=<PID> after the NFC JNI library is mapped. The watcher extracts the PID and starts device-side lldb-server automatically.
6. Connect host LLDB:

   gdb-remote 127.0.0.1:5039

   Recalculate the library load bias from the current PID's /proc/<PID>/maps, set the required breakpoints, then continue the process.

The watcher should be active before every NFC restart. Since catching is unconditional, restarting NFC while the watcher/debugger is not ready will still stop the new process.

## Compatibility

- Magisk with Zygisk enabled
- Android app process ABI: x86_64
- WSA NFC process name: com.android.nfc
- NFC JNI library: libnfc_nci_jni.so
