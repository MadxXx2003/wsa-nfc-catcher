#include <jni.h>
#include <android/log.h>

#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <pthread.h>
#include <unistd.h>

#include "zygisk.hpp"

namespace {

constexpr char kTag[] = "WsaNfcCatcher";
constexpr char kTargetProcess[] = "com.android.nfc";
constexpr char kTargetLibrary[] = "libnfc_nci_jni.so";
constexpr int kPollIntervalUs = 5000;
constexpr int kMaxPolls = 24000; // 120 seconds

void *watchForNfcLibrary(void *) {
    const pid_t pid = getpid();

    for (int attempt = 0; attempt < kMaxPolls; ++attempt) {
        bool library_loaded = false;
        FILE *maps = std::fopen("/proc/self/maps", "r");

        if (maps != nullptr) {
            char line[1024];
            while (std::fgets(line, sizeof(line), maps) != nullptr) {
                if (std::strstr(line, kTargetLibrary) != nullptr) {
                    library_loaded = true;
                    break;
                }
            }
            std::fclose(maps);
        }

        if (library_loaded) {
            __android_log_print(ANDROID_LOG_WARN, kTag,
                "CAUGHT %s pid=%d after %s was mapped; sending SIGSTOP",
                kTargetProcess, pid, kTargetLibrary);

            if (kill(pid, SIGSTOP) != 0) {
                __android_log_print(ANDROID_LOG_ERROR, kTag,
                    "SIGSTOP failed for pid=%d: %s", pid, std::strerror(errno));
                return nullptr;
            }

            __android_log_print(ANDROID_LOG_WARN, kTag,
                "NFC process pid=%d resumed from debugger stop", pid);
            return nullptr;
        }

        usleep(kPollIntervalUs);
    }

    __android_log_print(ANDROID_LOG_ERROR, kTag,
        "Timed out waiting for %s in pid=%d", kTargetLibrary, pid);
    return nullptr;
}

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

        is_target_ = std::strcmp(process_name, kTargetProcess) == 0;
        env_->ReleaseStringUTFChars(args->nice_name, process_name);
    }

    void postAppSpecialize(const zygisk::AppSpecializeArgs *) override {
        if (!is_target_)
            return;

        const pid_t pid = getpid();
        pthread_t thread;
        const int rc = pthread_create(&thread, nullptr, watchForNfcLibrary, nullptr);

        if (rc != 0) {
            __android_log_print(ANDROID_LOG_ERROR, kTag,
                "Could not start NFC library watcher for pid=%d: %s",
                pid, std::strerror(rc));
            return;
        }

        pthread_detach(thread);
        __android_log_print(ANDROID_LOG_INFO, kTag,
            "Specialization complete for %s pid=%d; watching for %s",
            kTargetProcess, pid, kTargetLibrary);
    }

private:
    JNIEnv *env_ = nullptr;
    bool is_target_ = false;
};

} // namespace

REGISTER_ZYGISK_MODULE(WsaNfcCatcher)
