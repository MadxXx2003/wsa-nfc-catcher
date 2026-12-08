#include <jni.h>
#include <android/log.h>
#include <sys/system_properties.h>
#include <sys/auxv.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>
#include <pthread.h>

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_set>

#include "zygisk.hpp"

namespace {

constexpr char kTag[] = "EtRuntimeInspector";
constexpr char kTargetProcess[] = "com.etisalat";
constexpr int kPollIntervalUs = 250000;
constexpr int kMaxPolls = 480; // 120 seconds
constexpr size_t kProcessNameSize = 256;

void logMessage(int priority, const char *format, ...) {
    char message[1024];
    char timestamp[48] = "time-unavailable";
    struct timespec now {};
    struct tm local {};

    if (clock_gettime(CLOCK_REALTIME, &now) == 0 &&
        localtime_r(&now.tv_sec, &local) != nullptr) {
        std::strftime(timestamp, sizeof(timestamp), "%Y-%m-%dT%H:%M:%S", &local);
    }

    va_list args;
    va_start(args, format);
    std::vsnprintf(message, sizeof(message), format, args);
    va_end(args);

    const long millis = (clock_gettime(CLOCK_REALTIME, &now) == 0)
        ? now.tv_nsec / 1000000L : 0L;
    __android_log_print(priority, kTag, "%s.%03ld pid=%d %s",
        timestamp, millis, getpid(), message);
}

bool isTargetProcess(const char *name) {
    if (name == nullptr)
        return false;

    constexpr size_t length = sizeof(kTargetProcess) - 1;
    return std::strncmp(name, kTargetProcess, length) == 0 &&
        (name[length] == '\0' || name[length] == ':');
}

void logProperty(const char *key) {
    char value[PROP_VALUE_MAX] = {};
    const int length = __system_property_get(key, value);
    logMessage(ANDROID_LOG_INFO, "property %s=%s",
        key, length > 0 ? value : "<unset>");
}

void logRuntimeSnapshot(const char *processName) {
    logMessage(ANDROID_LOG_INFO,
        "START process=%s pointer_bits=%zu", processName, sizeof(void *) * 8);

    constexpr const char *properties[] = {
        "ro.product.manufacturer",
        "ro.product.brand",
        "ro.product.model",
        "ro.product.device",
        "ro.build.fingerprint",
        "ro.build.version.release",
        "ro.build.version.sdk",
        "ro.product.cpu.abi",
        "ro.product.cpu.abilist",
        "ro.product.cpu.abilist32",
        "ro.product.cpu.abilist64",
        "ro.dalvik.vm.native.bridge"
    };

    for (const char *property : properties)
        logProperty(property);

    struct utsname system {};
    if (uname(&system) == 0) {
        const char *platform = reinterpret_cast<const char *>(getauxval(AT_PLATFORM));
        logMessage(ANDROID_LOG_INFO, "runtime uname.machine=%s AT_PLATFORM=%s",
            system.machine, platform != nullptr ? platform : "<unset>");
    } else {
        logMessage(ANDROID_LOG_WARN, "uname failed");
    }
}

bool isInterestingMapping(const char *line) {
    return std::strstr(line, "libhoudini") != nullptr ||
        std::strstr(line, "libJNI_OPT_v105.so") != nullptr;
}

void *watchNativeMappings(void *opaque) {
    const char *processName = static_cast<const char *>(opaque);
    std::unordered_set<std::string> seenMappings;

    logMessage(ANDROID_LOG_INFO,
        "MAP_WATCH_BEGIN process=%s duration_seconds=120", processName);

    for (int attempt = 0; attempt < kMaxPolls; ++attempt) {
        FILE *maps = std::fopen("/proc/self/maps", "r");
        if (maps != nullptr) {
            char line[1024];
            while (std::fgets(line, sizeof(line), maps) != nullptr) {
                if (!isInterestingMapping(line))
                    continue;

                if (seenMappings.insert(line).second) {
                    // The mapping line is diagnostic data read from this process.
                    logMessage(ANDROID_LOG_INFO, "native_mapping %s", line);
                }
            }
            std::fclose(maps);
        }

        usleep(kPollIntervalUs);
    }

    logMessage(ANDROID_LOG_INFO,
        "MAP_WATCH_END process=%s unique_relevant_mappings=%zu",
        processName, seenMappings.size());
    return nullptr;
}

class EtRuntimeInspector final : public zygisk::ModuleBase {
public:
    void preAppSpecialize(zygisk::AppSpecializeArgs *args) override {
        if (args == nullptr || args->nice_name == nullptr || env_ == nullptr)
            return;

        const char *name = env_->GetStringUTFChars(args->nice_name, nullptr);
        if (name == nullptr)
            return;

        if (isTargetProcess(name)) {
            std::snprintf(process_name_, sizeof(process_name_), "%s", name);
            is_target_ = true;
        }

        env_->ReleaseStringUTFChars(args->nice_name, name);
    }

    void onLoad(zygisk::Api *, JNIEnv *env) override {
        env_ = env;
    }

    void postAppSpecialize(const zygisk::AppSpecializeArgs *) override {
        if (!is_target_)
            return;

        logRuntimeSnapshot(process_name_);

        pthread_t thread;
        const int rc = pthread_create(&thread, nullptr, watchNativeMappings,
            static_cast<void *>(process_name_));

        if (rc != 0) {
            logMessage(ANDROID_LOG_ERROR,
                "Could not start native mapping watcher: pthread_create=%d", rc);
            return;
        }

        pthread_detach(thread);
    }

private:
    JNIEnv *env_ = nullptr;
    bool is_target_ = false;
    char process_name_[kProcessNameSize] = {};
};

} // namespace

REGISTER_ZYGISK_MODULE(EtRuntimeInspector)
