#include <jni.h>
#include <android/log.h>

#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>

#include "zygisk.hpp"

namespace {

constexpr char kTag[] = "WsaNfcCatcher";
constexpr char kTargetProcess[] = "com.android.nfc";
constexpr char kArmFile[] = "/data/local/tmp/wsa-nfc-catcher.arm";

class WsaNfcCatcher final : public zygisk::ModuleBase {
public:
    void onLoad(zygisk::Api *api, JNIEnv *env) override {
        api_ = api;
        env_ = env;
    }

    void preAppSpecialize(zygisk::AppSpecializeArgs *args) override {
        if (args == nullptr || args->nice_name == nullptr || env_ == nullptr)
            return;

        const char *process_name =
            env_->GetStringUTFChars(args->nice_name, nullptr);
        if (process_name == nullptr)
            return;

        const bool is_target =
            std::strcmp(process_name, kTargetProcess) == 0;
        env_->ReleaseStringUTFChars(args->nice_name, process_name);

        if (!is_target)
            return;

        // The marker is deliberately external to the module so interception can
        // be armed/disarmed without reinstalling or rebooting the module.
        const int arm_fd = open(kArmFile, O_RDONLY | O_CLOEXEC);
        if (arm_fd < 0) {
            __android_log_print(ANDROID_LOG_DEBUG, kTag,
                                "NFC child pid=%d not intercepted (arm marker unavailable: %s)",
                                getpid(), std::strerror(errno));
            return;
        }
        close(arm_fd);

        const pid_t pid = getpid();
        __android_log_print(ANDROID_LOG_WARN, kTag,
                            "CAUGHT %s pid=%d in preAppSpecialize; sending SIGSTOP before app specialization",
                            kTargetProcess, pid);

        // The child stops itself here. Attach LLDB to this PID, set the
        // library-load/NFA breakpoints, then continue it from LLDB.
        if (raise(SIGSTOP) != 0) {
            __android_log_print(ANDROID_LOG_ERROR, kTag,
                                "SIGSTOP failed for pid=%d: %s",
                                pid, std::strerror(errno));
            return;
        }

        __android_log_print(ANDROID_LOG_WARN, kTag,
                            "NFC child pid=%d resumed from debugger stop", pid);
    }

private:
    zygisk::Api *api_ = nullptr;
    JNIEnv *env_ = nullptr;
};

} // namespace

REGISTER_ZYGISK_MODULE(WsaNfcCatcher)
