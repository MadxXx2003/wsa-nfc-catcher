#include <jni.h>
#include <android/log.h>

#include <elf.h>
#include <cerrno>
#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <pthread.h>
#include <sys/mman.h>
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

// This compatibility patch is intentionally locked to the exact WSA library
// analyzed during disassembly. A different build is never modified.
constexpr char kExpectedBuildIdHex[] = "0970622cc7d94054f6bd5d66b22c3c00";
constexpr uint8_t kExpectedBuildId[] = {
    0x09, 0x70, 0x62, 0x2c, 0xc7, 0xd9, 0x40, 0x54,
    0xf6, 0xbd, 0x5d, 0x66, 0xb2, 0x2c, 0x3c, 0x00
};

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


bool readExactAt(int fd, void *buffer, size_t length, off_t offset) {
    auto *out = static_cast<uint8_t *>(buffer);
    size_t done = 0;
    while (done < length) {
        const ssize_t got = pread(fd, out + done, length - done,
                                  offset + static_cast<off_t>(done));
        if (got < 0 && errno == EINTR)
            continue;
        if (got <= 0)
            return false;
        done += static_cast<size_t>(got);
    }
    return true;
}

bool hasExpectedBuildId() {
    const int fd = open(kTargetLibrary, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        __android_log_print(ANDROID_LOG_WARN, kTag,
            "ROUTING-FIX skipped: cannot open mapped JNI library for build-ID check: %s",
            std::strerror(errno));
        return false;
    }

    Elf64_Ehdr ehdr{};
    if (!readExactAt(fd, &ehdr, sizeof(ehdr), 0) ||
        std::memcmp(ehdr.e_ident, ELFMAG, SELFMAG) != 0 ||
        ehdr.e_ident[EI_CLASS] != ELFCLASS64 ||
        ehdr.e_ident[EI_DATA] != ELFDATA2LSB ||
        ehdr.e_machine != EM_X86_64 ||
        ehdr.e_phentsize != sizeof(Elf64_Phdr) ||
        ehdr.e_phnum == 0 || ehdr.e_phnum > 128) {
        close(fd);
        __android_log_print(ANDROID_LOG_WARN, kTag,
            "ROUTING-FIX skipped: target library is not the expected ELF64 x86-64 image");
        return false;
    }

    bool matched = false;
    Elf64_Phdr phdrs[128]{};
    if (!readExactAt(fd, phdrs, ehdr.e_phnum * sizeof(Elf64_Phdr),
                     static_cast<off_t>(ehdr.e_phoff))) {
        close(fd);
        __android_log_print(ANDROID_LOG_WARN, kTag,
            "ROUTING-FIX skipped: could not read ELF program headers");
        return false;
    }

    uint8_t notes[65536];
    for (uint16_t i = 0; i < ehdr.e_phnum && !matched; ++i) {
        const Elf64_Phdr &ph = phdrs[i];
        if (ph.p_type != PT_NOTE || ph.p_filesz < sizeof(Elf64_Nhdr) ||
            ph.p_filesz > sizeof(notes))
            continue;
        if (!readExactAt(fd, notes, static_cast<size_t>(ph.p_filesz),
                         static_cast<off_t>(ph.p_offset)))
            continue;

        size_t pos = 0;
        const size_t end = static_cast<size_t>(ph.p_filesz);
        while (pos + sizeof(Elf64_Nhdr) <= end) {
            Elf64_Nhdr note{};
            std::memcpy(&note, notes + pos, sizeof(note));
            pos += sizeof(note);

            const size_t name_size = (static_cast<size_t>(note.n_namesz) + 3u) & ~size_t(3u);
            const size_t desc_size = (static_cast<size_t>(note.n_descsz) + 3u) & ~size_t(3u);
            if (name_size > end - pos)
                break;
            const uint8_t *name = notes + pos;
            pos += name_size;
            if (desc_size > end - pos)
                break;
            const uint8_t *desc = notes + pos;
            pos += desc_size;

            if (note.n_type == NT_GNU_BUILD_ID && note.n_namesz == 4 &&
                std::memcmp(name, "GNU", 4) == 0) {
                matched = note.n_descsz == sizeof(kExpectedBuildId) &&
                    std::memcmp(desc, kExpectedBuildId,
                                sizeof(kExpectedBuildId)) == 0;
                break;
            }
        }
    }

    close(fd);
    if (!matched) {
        __android_log_print(ANDROID_LOG_WARN, kTag,
            "ROUTING-FIX skipped: JNI build ID does not match expected %s",
            kExpectedBuildIdHex);
    }
    return matched;
}

bool findMappingProtection(uintptr_t address, size_t length, int &protection) {
    FILE *maps = std::fopen("/proc/self/maps", "r");
    if (maps == nullptr)
        return false;

    bool found = false;
    char line[2048];
    while (std::fgets(line, sizeof(line), maps) != nullptr) {
        unsigned long long start = 0;
        unsigned long long end = 0;
        char permissions[5] = {};
        if (std::sscanf(line, "%llx-%llx %4s",
                        &start, &end, permissions) != 3)
            continue;
        if (address < static_cast<uintptr_t>(start) ||
            address > static_cast<uintptr_t>(end) ||
            length > end - address)
            continue;

        protection = 0;
        if (permissions[0] == 'r') protection |= PROT_READ;
        if (permissions[1] == 'w') protection |= PROT_WRITE;
        if (permissions[2] == 'x') protection |= PROT_EXEC;
        found = (protection & (PROT_READ | PROT_EXEC)) ==
                (PROT_READ | PROT_EXEC);
        break;
    }

    std::fclose(maps);
    return found;
}

struct WaitCallPatch {
    uintptr_t offset;
    uint8_t expected[5];
    const char *name;
};

// These are the five direct calls to CondVar::wait(Mutex&) in
// RoutingManager::disableRoutingToHost() for build ID 0970622c... .
constexpr WaitCallPatch kRoutingClearWaits[] = {
    {0x139fc3, {0xe8, 0x48, 0x46, 0x0f, 0x00}, "clear-ISO-DEP"},
    {0x13a082, {0xe8, 0x89, 0x45, 0x0f, 0x00}, "clear-tech-A"},
    {0x13a141, {0xe8, 0xca, 0x44, 0x0f, 0x00}, "clear-tech-B"},
    {0x13a200, {0xe8, 0x0b, 0x44, 0x0f, 0x00}, "clear-tech-F"},
    {0x13a2b5, {0xe8, 0x56, 0x43, 0x0f, 0x00}, "clear-T3T"}
};

bool applyRoutingClearWaitBypass(uintptr_t load_bias) {
#if !defined(__x86_64__)
    (void)load_bias;
    return false;
#else
    if (!hasExpectedBuildId())
        return false;

    struct RuntimeSite {
        uintptr_t address;
        const WaitCallPatch *patch;
    };
    RuntimeSite sites[sizeof(kRoutingClearWaits) / sizeof(kRoutingClearWaits[0])]{};
    bool all_original = true;
    bool all_nop = true;

    for (size_t i = 0; i < sizeof(kRoutingClearWaits) / sizeof(kRoutingClearWaits[0]); ++i) {
        sites[i].address = load_bias + kRoutingClearWaits[i].offset;
        sites[i].patch = &kRoutingClearWaits[i];

        if (!isExecutableRange(sites[i].address, 5)) {
            __android_log_print(ANDROID_LOG_WARN, kTag,
                "ROUTING-FIX skipped: %s callsite is not executable",
                sites[i].patch->name);
            return false;
        }

        const auto *bytes =
            reinterpret_cast<const volatile uint8_t *>(sites[i].address);
        bool original = true;
        bool nop = true;
        for (size_t j = 0; j < 5; ++j) {
            original &= bytes[j] == sites[i].patch->expected[j];
            nop &= bytes[j] == 0x90;
        }
        all_original &= original;
        all_nop &= nop;
    }

    if (all_nop) {
        __android_log_print(ANDROID_LOG_INFO, kTag,
            "ROUTING-FIX already active: all five clear-only wait calls are NOPs");
        return true;
    }
    if (!all_original) {
        __android_log_print(ANDROID_LOG_ERROR, kTag,
            "ROUTING-FIX refused: one or more routing callsites do not match "
            "the exact expected instructions; no code was changed");
        return false;
    }

    const long page_size_long = sysconf(_SC_PAGESIZE);
    if (page_size_long <= 0) {
        __android_log_print(ANDROID_LOG_ERROR, kTag,
            "ROUTING-FIX refused: invalid system page size");
        return false;
    }
    const uintptr_t page_size = static_cast<uintptr_t>(page_size_long);
    if ((page_size & (page_size - 1u)) != 0) {
        __android_log_print(ANDROID_LOG_ERROR, kTag,
            "ROUTING-FIX refused: system page size is not a power of two");
        return false;
    }

    uintptr_t pages[2]{};
    int original_protection[2]{};
    size_t page_count = 0;

    for (const RuntimeSite &site : sites) {
        const uintptr_t page = site.address & ~(page_size - 1u);
        bool seen = false;
        for (size_t j = 0; j < page_count; ++j)
            seen |= pages[j] == page;
        if (seen)
            continue;
        if (page_count >= 2 ||
            !findMappingProtection(page, page_size, original_protection[page_count])) {
            __android_log_print(ANDROID_LOG_ERROR, kTag,
                "ROUTING-FIX refused: a patch page is not wholly inside readable executable memory");
            return false;
        }
        pages[page_count++] = page;
    }

    size_t writable_pages = 0;
    for (; writable_pages < page_count; ++writable_pages) {
        if (mprotect(reinterpret_cast<void *>(pages[writable_pages]),
                     page_size, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) {
            __android_log_print(ANDROID_LOG_ERROR, kTag,
                "ROUTING-FIX: mprotect failed at page 0x%" PRIxPTR ": %s",
                pages[writable_pages], std::strerror(errno));
            break;
        }
    }

    if (writable_pages != page_count) {
        while (writable_pages > 0) {
            --writable_pages;
            (void)mprotect(reinterpret_cast<void *>(pages[writable_pages]),
                           page_size, original_protection[writable_pages]);
        }
        return false;
    }

    // Revalidate after changing page permissions, then replace only the five
    // validated call instructions with 5-byte NOP sequences.
    bool still_original = true;
    for (const RuntimeSite &site : sites) {
        auto *bytes = reinterpret_cast<volatile uint8_t *>(site.address);
        for (size_t j = 0; j < 5; ++j)
            still_original &= bytes[j] == site.patch->expected[j];
    }

    if (still_original) {
        for (const RuntimeSite &site : sites) {
            auto *bytes = reinterpret_cast<volatile uint8_t *>(site.address);
            for (size_t j = 0; j < 5; ++j)
                bytes[j] = 0x90;
            __builtin___clear_cache(
                reinterpret_cast<char *>(site.address),
                reinterpret_cast<char *>(site.address + 5));
        }
    }

    bool restored = true;
    for (size_t i = 0; i < page_count; ++i) {
        if (mprotect(reinterpret_cast<void *>(pages[i]), page_size,
                     original_protection[i]) != 0) {
            restored = false;
            __android_log_print(ANDROID_LOG_ERROR, kTag,
                "ROUTING-FIX: failed to restore page protection at 0x%" PRIxPTR ": %s",
                pages[i], std::strerror(errno));
        }
    }

    if (!still_original || !restored) {
        __android_log_print(ANDROID_LOG_ERROR, kTag,
            "ROUTING-FIX did not complete cleanly (revalidated=%d protections_restored=%d)",
            still_original, restored);
        return false;
    }

    __android_log_print(ANDROID_LOG_WARN, kTag,
        "ROUTING-FIX ACTIVE: bypassed only the five CondVar::wait calls "
        "inside disableRoutingToHost(); the EE clear requests remain queued. "
        "All other waits and callbacks are untouched");
    return true;
#endif
}

void runRoutingDiagnosticsAndFix(uintptr_t load_bias) {
    logRoutingProbe(load_bias);
    (void)applyRoutingClearWaitBypass(load_bias);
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
                runRoutingDiagnosticsAndFix(mappings.load_bias);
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
            runRoutingDiagnosticsAndFix(mappings.load_bias);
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
