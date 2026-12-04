/*
 * Exosphere Patcher - On-console Atmosphere package3 -> exosphere.bin patcher
 * Copyright (c) 2026
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include <vector>
#include <switch.h>

#include "patcher_core.hpp"

namespace {

constexpr const char* APP_DIR          = "sdmc:/switch/exosphere_patcher";
constexpr const char* ID_CACHE_PATH    = "sdmc:/switch/exosphere_patcher/device_id.txt";
constexpr const char* LOCAL_CAL0_PATH  = "sdmc:/switch/exosphere_patcher/PRODINFO";
constexpr const char* ROOT_CAL0_PATH   = "sdmc:/PRODINFO";
constexpr const char* PKG3_PATH        = "sdmc:/atmosphere/package3";
constexpr const char* EXO_OUT_PATH     = "sdmc:/atmosphere/exosphere.bin";
constexpr const char* EXO_TMP_PATH     = "sdmc:/atmosphere/exosphere.bin.tmp";
constexpr const char* HEKATE_INI_PATH  = "sdmc:/bootloader/hekate_ipl.ini";

bool read_file_bytes(const char* path, std::vector<uint8_t>& out, size_t max_bytes = 0) {
    FILE* f = std::fopen(path, "rb");
    if (!f) return false;
    std::fseek(f, 0, SEEK_END);
    const long sz = std::ftell(f);
    if (sz <= 0) {
        std::fclose(f);
        return false;
    }
    const size_t to_read = (max_bytes > 0 && static_cast<size_t>(sz) > max_bytes)
                               ? max_bytes
                               : static_cast<size_t>(sz);
    std::fseek(f, 0, SEEK_SET);
    out.resize(to_read);
    const size_t got = std::fread(out.data(), 1, to_read, f);
    std::fclose(f);
    return got == to_read;
}

bool write_file_atomic(const char* final_path, const char* tmp_path, const uint8_t* data, size_t size) {
    FILE* f = std::fopen(tmp_path, "wb");
    if (!f) return false;
    const size_t written = std::fwrite(data, 1, size, f);
    std::fflush(f);
    const int close_rc = std::fclose(f);
    if (written != size || close_rc != 0) {
        std::remove(tmp_path);
        return false;
    }
    std::remove(final_path);
    if (std::rename(tmp_path, final_path) != 0) {
        std::remove(tmp_path);
        return false;
    }
    return true;
}

void save_id_cache(uint64_t id_56) {
    mkdir("sdmc:/switch", 0777);
    mkdir(APP_DIR, 0777);
    char buf[32];
    const int n = std::snprintf(buf, sizeof(buf), "0x%014llX\n", static_cast<unsigned long long>(id_56));
    if (n > 0) {
        write_file_atomic(
            ID_CACHE_PATH,
            "sdmc:/switch/exosphere_patcher/device_id.txt.tmp",
            reinterpret_cast<const uint8_t*>(buf),
            static_cast<size_t>(n)
        );
    }
}

bool resolve_target_device_id(uint64_t& out_id_56, std::string& out_source) {
    // 1. Explicit / cached config file: sdmc:/switch/exosphere_patcher/device_id.txt
    std::vector<uint8_t> raw;
    if (read_file_bytes(ID_CACHE_PATH, raw, 256) && !raw.empty()) {
        std::string txt(reinterpret_cast<const char*>(raw.data()), raw.size());
        if (exopatch::parse_device_id_text(txt, out_id_56)) {
            out_source = ID_CACHE_PATH;
            return true;
        }
    }

    // 2. Decrypted CAL0 PRODINFO file on SD card (only first 0x4400 bytes needed)
    for (const char* cal_path : {LOCAL_CAL0_PATH, ROOT_CAL0_PATH}) {
        if (read_file_bytes(cal_path, raw, 0x4400) &&
            exopatch::extract_device_id_from_cal0(raw.data(), raw.size(), out_id_56)) {
            save_id_cache(out_id_56);
            out_source = std::string(cal_path) + " (cached)";
            return true;
        }
    }

    // 3. Active set:cal calibration service (when running with full service access)
    if (R_SUCCEEDED(setcalInitialize())) {
        u64 cal_id = 0;
        const Result rc = setcalGetDeviceId(&cal_id);
        setcalExit();
        if (R_SUCCEEDED(rc) && (cal_id & exopatch::DEVICE_ID_56_MASK) != 0) {
            out_id_56 = cal_id & exopatch::DEVICE_ID_56_MASK;
            save_id_cache(out_id_56);
            out_source = "set:cal (cached)";
            return true;
        }
    }

    // 4. Active Exosphere TZRAM runtime via spl: (works in Applet & Title Override modes)
    if (R_SUCCEEDED(splInitialize())) {
        u64 spl_id = 0;
        const Result rc = splGetConfig(SplConfigItem_DeviceId, &spl_id);
        splExit();
        if (R_SUCCEEDED(rc) && (spl_id & exopatch::DEVICE_ID_56_MASK) != 0) {
            out_id_56 = spl_id & exopatch::DEVICE_ID_56_MASK;
            save_id_cache(out_id_56);
            out_source = "spl: active secmon (cached)";
            return true;
        }
    }

    return false;
}

void run_patch_workflow() {
    std::printf("\x1b[2J\x1b[1;1H");
    std::printf("\x1b[36;1m========================================================\x1b[0m\n");
    std::printf("\x1b[36;1m   Exosphere Patcher v1.0.0  (package3 -> exosphere)    \x1b[0m\n");
    std::printf("\x1b[36;1m========================================================\x1b[0m\n\n");
    consoleUpdate(nullptr);

    uint64_t target_id = 0;
    std::string id_source;
    if (!resolve_target_device_id(target_id, id_source)) {
        std::printf("\x1b[31;1m[ERROR] Could not determine target 56-bit DeviceId!\x1b[0m\n");
        std::printf("Place your hex ID in %s\n", ID_CACHE_PATH);
        consoleUpdate(nullptr);
        return;
    }

    std::printf("[*] Target 56-bit ID  : 0x%014llX\n", static_cast<unsigned long long>(target_id));
    std::printf("[*] ID Source         : %s\n", id_source.c_str());
    std::printf("[*] Reading           : %s\n", PKG3_PATH);
    consoleUpdate(nullptr);

    std::vector<uint8_t> pkg3;
    if (!read_file_bytes(PKG3_PATH, pkg3)) {
        std::printf("\n\x1b[31;1m[ERROR] Failed to read %s!\x1b[0m\n", PKG3_PATH);
        consoleUpdate(nullptr);
        return;
    }

    std::vector<uint8_t> patched_exo;
    exopatch::Package3Info info{};
    uint32_t fn_off  = 0;
    uint32_t old_lz4 = 0;
    uint32_t new_lz4 = 0;
    std::string err;

    if (!exopatch::build_patched_exosphere_from_package3(
            pkg3, target_id, patched_exo, info, fn_off, old_lz4, new_lz4, err)) {
        std::printf("\n\x1b[31;1m[ERROR] %s\x1b[0m\n", err.c_str());
        consoleUpdate(nullptr);
        return;
    }

    std::printf("[+] Atmosphere build  : %u.%u.%u (git %08X, max HOS %u.%u.%u)\n",
                info.ams_major, info.ams_minor, info.ams_micro,
                info.git_rev,
                info.hos_major, info.hos_minor, info.hos_micro);
    std::printf("[+] Extracted secmon  : +0x%06X (%u bytes)\n", info.exo_off, info.exo_size);
    std::printf("[+] Patched GetDevId  : +0x%05X (LZ4 %u -> %u bytes)\n", fn_off, old_lz4, new_lz4);
    std::printf("[+] RAM Self-Test     : \x1b[32;1mPASSED\x1b[0m\n");
    consoleUpdate(nullptr);

    if (!write_file_atomic(EXO_OUT_PATH, EXO_TMP_PATH, patched_exo.data(), patched_exo.size())) {
        std::printf("\n\x1b[31;1m[ERROR] Failed writing %s!\x1b[0m\n", EXO_OUT_PATH);
        consoleUpdate(nullptr);
        return;
    }
    std::printf("[+] Wrote output      : \x1b[32;1m%s\x1b[0m (%zu bytes)\n", EXO_OUT_PATH, patched_exo.size());

    std::vector<uint8_t> ini_raw;
    if (read_file_bytes(HEKATE_INI_PATH, ini_raw)) {
        std::string ini_str(reinterpret_cast<const char*>(ini_raw.data()), ini_raw.size());
        bool modified = false;
        exopatch::ensure_hekate_ini_secmon(ini_str, modified);
        if (modified) {
            if (write_file_atomic(
                    HEKATE_INI_PATH,
                    "sdmc:/bootloader/hekate_ipl.ini.tmp",
                    reinterpret_cast<const uint8_t*>(ini_str.data()),
                    ini_str.size())) {
                std::printf("[+] hekate_ipl.ini    : \x1b[33;1mrestored secmon=atmosphere/exosphere.bin\x1b[0m\n");
            } else {
                std::printf("[!] hekate_ipl.ini    : \x1b[31;1mfailed to write update\x1b[0m\n");
            }
        } else {
            std::printf("[+] hekate_ipl.ini    : \x1b[32;1msecmon entry verified\x1b[0m\n");
        }
    } else {
        std::printf("[i] hekate_ipl.ini    : not found (skipped)\n");
    }

    std::printf("\n\x1b[32;1m========================================================\x1b[0m\n");
    std::printf("\x1b[32;1m   SYNC COMPLETE! Safe to reboot into Atmosphere.       \x1b[0m\n");
    std::printf("\x1b[32;1m========================================================\x1b[0m\n");
    consoleUpdate(nullptr);
}

} // namespace

int main(int argc, char* argv[]) {
    (void)argc;
    (void)argv;

    consoleInit(nullptr);
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeDefault(&pad);

    run_patch_workflow();
    std::printf("\nPress [+] to exit or [A] to run again.\n");
    consoleUpdate(nullptr);

    while (appletMainLoop()) {
        padUpdate(&pad);
        const uint64_t kDown = padGetButtonsDown(&pad);

        if (kDown & HidNpadButton_Plus) {
            break;
        }
        if (kDown & HidNpadButton_A) {
            run_patch_workflow();
            std::printf("\nPress [+] to exit or [A] to run again.\n");
            consoleUpdate(nullptr);
        }

        svcSleepThread(16'666'666ULL);
    }

    consoleExit(nullptr);
    return 0;
}
