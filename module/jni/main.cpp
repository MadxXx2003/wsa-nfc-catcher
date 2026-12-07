#include <jni.h>
#include <android/log.h>

#include <cerrno>
#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <pthread.h>
#include <unistd.h>

#include "zygisk.hpp"

namespace {

constexpr char kTag[] = "WsaNfcOverride";
constexpr char kTargetProcess[] = "com.android.nfc";
constexpr char kTargetLibrary[] =
    "/apex/com.android.nfcservices/lib64/libnfc_nci_jni.so";

// ELF virtual address and file offset are identical for this PT_LOAD mapping.
constexpr uintptr_t kModeGlobalOffset = 0x247638;
constexpr unsigned long long kDataSegmentFileOffset = 0x247000;
constexpr uint32_t kExpectedOriginalMode = 1;
constexpr uint32_t kOverrideMode = 2;
constexpr int kPollIntervalUs = 5000;
constexpr int kMaxPolls = 24000; // 120 seconds

struct LibraryMappings {
    uintptr_t load_bias = 0;
    bool have_load_bias = false;
    uintptr_t data_start = 0;
    uintptr_t data_end = 0;
    bool data_writable = false;
    bool have_data_mapping = false;
};

bool findLibraryMappings(LibraryMappings &result) {
    FILE *maps = std::fopen("/proc/self/maps", "r");
    if (maps == nullptr) {
        __android_log_print(ANDROID_LOG_ERROR, kTag,
            "Cannot open /proc/self/maps: %s", std::strerror(errno));
        return false;
    }

    char line[2048];
    while (std::fgets(line, sizeof(line), maps) != nullptr) {
        if (std::strstr(line, kTargetLibrary) == nullptr)
            continue;

        unsigned long long start = 0;
        unsigned long long end = 0;
        unsigned long long file_offset = 0;
        char permissions[5] = {};

        if (std::sscanf(line, "%llx-%llx %4s %llx",
                &start, &end, permissions, &file_offset) != 4) {
            continue;
        }

        if (file_offset == 0) {
            result.load_bias = static_cast<uintptr_t>(start);
            result.have_load_bias = true;
        }

        if (file_offset == kDataSegmentFileOffset) {
            result.data_start = static_cast<uintptr_t>(start);
            result.data_end = static_cast<uintptr_t>(end);
            result.data_writable = permissions[1] == 'w';
            result.have_data_mapping = true;
        }
    }

    std::fclose(maps);
    return result.have_load_bias && result.have_data_mapping;
}


bool isExecutableRange(uintptr_t address, size_t length) {
    FILE *maps = std::fopen("/proc/self/maps", "r");
    if (maps == nullptr)
        return false;

    bool executable = false;
    char line[2048];
    while (std::fgets(line, sizeof(line), maps) != nullptr) {
        unsigned long long start = 0;
        unsigned long long end = 0;
        char permissions[5] = {};
        if (std::sscanf(line, "%llx-%llx %4s", &start, &end, permissions) != 3)
            continue;

        if (permissions[0] == 'r' && permissions[2] == 'x' &&
            address >= static_cast<uintptr_t>(start) &&
            address <= static_cast<uintptr_t>(end) &&
            length <= end - address) {
            executable = true;
            break;
        }
    }

    std::fclose(maps);
    return executable;
}

// Read-only routing diagnostics. These offsets are from the analyzed WSA
// libnfc_nci_jni.so; no code or routing state is changed by this probe.
void logCodeBytes(uintptr_t load_bias, uintptr_t elf_offset, const char *label) {
    constexpr size_t kBytes = 16;
    const uintptr_t address = load_bias + elf_offset;
    if (!isExecutableRange(address, kBytes)) {
        __android_log_print(ANDROID_LOG_WARN, kTag,
            "ROUTING-PROBE %s offset=0x%" PRIxPTR
            ": not inside a readable executable mapping", label, elf_offset);
        return;
    }

    const auto *bytes = reinterpret_cast<const volatile uint8_t *>(address);
    char hex[kBytes * 3 + 1] = {};
    for (size_t i = 0; i < kBytes; ++i) {
        std::snprintf(hex + i * 3, sizeof(hex) - i * 3,
            "%02x%s", bytes[i], i + 1 == kBytes ? "" : " ");
    }

    __android_log_print(ANDROID_LOG_INFO, kTag,
        "ROUTING-PROBE %s offset=0x%" PRIxPTR " address=0x%" PRIxPTR
        " bytes=%s", label, elf_offset, address, hex);
}

void logRoutingProbe(uintptr_t load_bias) {
    logCodeBytes(load_bias, 0x139ee0, "disableRoutingToHost");
    logCodeBytes(load_bias, 0x139fc3, "first-routing-wait-call");
    logCodeBytes(load_bias, 0x13a082, "second-routing-wait-call");
    logCodeBytes(load_bias, 0x13a141, "third-routing-wait-call");
    logCodeBytes(load_bias, 0x13a200, "fourth-routing-wait-call");
    logCodeBytes(load_bias, 0x13a2b5, "fifth-routing-wait-call");
    logCodeBytes(load_bias, 0x137420, "nfaEeCallback");
    logCodeBytes(load_bias, 0x1374ad, "callback-notify-24b0b4");
    logCodeBytes(load_bias, 0x1376f4, "callback-notify-24b10c");
    logCodeBytes(load_bias, 0x1377b4, "callback-notify-24b26c");
    logCodeBytes(load_bias, 0x137889, "callback-notify-24b1bc");
    logCodeBytes(load_bias, 0x1378ad, "callback-notify-24b10c-late");
    logCodeBytes(load_bias, 0x137999, "callback-notify-24b164");
    logCodeBytes(load_bias, 0x137a5e, "callback-notify-24b10c-final");
}

void *overrideNfcInitMode(void *) {
    const pid_t pid = getpid();

    __android_log_print(ANDROID_LOG_INFO, kTag,
        "Mode override worker started for %s pid=%d; waiting for %s",
        kTargetProcess, pid, kTargetLibrary);

    for (int attempt = 0; attempt < kMaxPolls; ++attempt) {
        LibraryMappings mappings;

        if (findLibraryMappings(mappings)) {
            const uintptr_t target_address =
                mappings.load_bias + kModeGlobalOffset;

            if (!mappings.data_writable ||
                target_address < mappings.data_start ||
                target_address + sizeof(uint32_t) > mappings.data_end) {
                __android_log_print(ANDROID_LOG_ERROR, kTag,
                    "Library mapped but mode global is not in the writable .data mapping "
                    "(pid=%d base=0x%" PRIxPTR " data=0x%" PRIxPTR
                    "-0x%" PRIxPTR " writable=%d target=0x%" PRIxPTR ")",
                    pid, mappings.load_bias, mappings.data_start,
                    mappings.data_end, mappings.data_writable, target_address);
                return nullptr;
            }

            auto *mode = reinterpret_cast<volatile uint32_t *>(target_address);
            const uint32_t current_mode = *mode;

            __android_log_print(ANDROID_LOG_INFO, kTag,
                "Found NFC JNI library pid=%d base=0x%" PRIxPTR
                " mode_global=0x%" PRIxPTR " current=%" PRIu32,
                pid, mappings.load_bias, target_address, current_mode);

            if (current_mode == kOverrideMode) {
                __android_log_print(ANDROID_LOG_INFO, kTag,
                    "Mode global is already %u; no write needed", kOverrideMode);
                logRoutingProbe(mappings.load_bias);
                return nullptr;
            }

            if (current_mode != kExpectedOriginalMode) {
                __android_log_print(ANDROID_LOG_ERROR, kTag,
                    "Refusing to patch unexpected mode value %" PRIu32
                    " (expected %u); leaving NFC unchanged",
                    current_mode, kExpectedOriginalMode);
                return nullptr;
            }

            *mode = kOverrideMode;
            const uint32_t verified_mode = *mode;

            if (verified_mode != kOverrideMode) {
                __android_log_print(ANDROID_LOG_ERROR, kTag,
                    "Mode write verification failed: read back %" PRIu32,
                    verified_mode);
                return nullptr;
            }

            __android_log_print(ANDROID_LOG_WARN, kTag,
                "SUCCESS: changed NFC partial-init default from %u to %u "
                "at 0x%" PRIxPTR " for pid=%d",
                kExpectedOriginalMode, kOverrideMode, target_address, pid);

            // Keep the proven mode override intact, then collect read-only
            // bytes from the routing wait/notification paths for this exact
            // process and mapped library.
            logRoutingProbe(mappings.load_bias);
            return nullptr;
        }

        usleep(kPollIntervalUs);
    }

    __android_log_print(ANDROID_LOG_ERROR, kTag,
        "Timed out after 120 seconds waiting for %s in pid=%d; mode was not changed",
        kTargetLibrary, pid);
    return nullptr;
}

class WsaNfcOverride final : public zygisk::ModuleBase {
public:
    void onLoad(zygisk::Api *, JNIEnv *env) override {
        env_ = env;
        __android_log_print(ANDROID_LOG_INFO, kTag,
            "Zygisk module loaded");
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

        if (is_target_) {
            __android_log_print(ANDROID_LOG_INFO, kTag,
                "Matched target process %s before specialization",
                kTargetProcess);
        }
    }

    void postAppSpecialize(const zygisk::AppSpecializeArgs *) override {
        if (!is_target_)
            return;

        pthread_t thread;
        const int rc = pthread_create(&thread, nullptr, overrideNfcInitMode, nullptr);

        if (rc != 0) {
            __android_log_print(ANDROID_LOG_ERROR, kTag,
                "Could not start mode override worker: %s", std::strerror(rc));
            return;
        }

        pthread_detach(thread);
        __android_log_print(ANDROID_LOG_INFO, kTag,
            "Specialization complete for %s; mode-2 override worker detached",
            kTargetProcess);
    }

private:
    JNIEnv *env_ = nullptr;
    bool is_target_ = false;
};

} // namespace

REGISTER_ZYGISK_MODULE(WsaNfcOverride)
