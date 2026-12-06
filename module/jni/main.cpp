#include <jni.h>
#include <android/log.h>

#include <cerrno>
#include <csignal>
#include <cstring>
#include <unistd.h>

#include "zygisk.hpp"

namespace {

constexpr char kTag[] = "WsaNfcCatcher";
constexpr char kTargetProcess[] = "com.android.nfc";

class WsaNfcCatcher final : public zygisk::ModuleBase {
public:
    void onLoad(zygisk::Api *, JNIEnv *env) override {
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

        const pid_t pid = getpid();
        __android_log_print(ANDROID_LOG_WARN, kTag,
                            "CAUGHT %s pid=%d in preAppSpecialize; sending SIGSTOP",
                            kTargetProcess, pid);

        // Stop every NFC process before app specialization and JNI startup.
        // LLDB must attach and resume this PID before NFC can continue.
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
    JNIEnv *env_ = nullptr;
};

} // namespace

REGISTER_ZYGISK_MODULE(WsaNfcCatcher)
