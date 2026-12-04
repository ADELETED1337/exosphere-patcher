/*
 * Host unit tests for Exosphere Patcher (self-contained, zero external fixtures)
 * SPDX-License-Identifier: GPL-2.0-only
 */
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "patcher_core.hpp"

int main() {
    constexpr uint64_t TEST_ID_56 = 0x0011223344556677ULL;

    // 1. Test parse_device_id_text formats
    {
        uint64_t parsed = 0;
        assert(exopatch::parse_device_id_text("NX6211223344556677-0\n", parsed) && parsed == TEST_ID_56);
        assert(exopatch::parse_device_id_text("0x0011223344556677", parsed) && parsed == TEST_ID_56);
        assert(exopatch::parse_device_id_text("6311223344556677", parsed) && parsed == TEST_ID_56);
        assert(!exopatch::parse_device_id_text("invalid", parsed));
        std::printf("[PASS] DeviceId text parser\n");
    }

    // 2. Test CAL0 PRODINFO DeviceId extraction (EccB233 & Rsa2048 layouts)
    {
        std::vector<uint8_t> cal0(0x4400, 0);
        std::memcpy(cal0.data(), "CAL0", 4);
        std::memcpy(cal0.data() + 0x480 + 0xC4, "NX6211223344556677-0", 20);
        uint64_t extracted = 0;
        assert(exopatch::extract_device_id_from_cal0(cal0.data(), cal0.size(), extracted));
        assert(extracted == TEST_ID_56);

        // Clear EccB233 and test Rsa2048DeviceCertificate region (OLED)
        std::memset(cal0.data() + 0x480 + 0xC4, 0, 20);
        std::memcpy(cal0.data() + 0x4084, "NX63AABBCCDDEEFF11-0", 20);
        assert(exopatch::extract_device_id_from_cal0(cal0.data(), cal0.size(), extracted));
        assert(extracted == 0x00AABBCCDDEEFF11ULL);
        std::printf("[PASS] CAL0 EccB233 & Rsa2048 DeviceId extractor\n");
    }

    // 3. Test end-to-end synthetic package3 -> loader_stub -> LZ4 -> GetDeviceId patch -> RAM self-test
    {
        // Build a synthetic 0x2000-byte program image containing stock GetDeviceId + DecryptDeviceUniqueData caller
        std::vector<uint8_t> prog(0x2000, 0);
        for (size_t i = 0; i < prog.size(); i += 4) {
            exopatch::write_le32(prog.data() + i, 0xD503201Fu); // nop
        }

        // Place stock GetDeviceId() at +0x800
        const uint32_t fn_off = 0x800;
        const uint32_t stock_fn[] = {
            0x90000000u, // adrp x0, 0
            0xF9400001u, // ldr  x1, [x0]
            0xB9420420u, // ldr  w0, [x1, #516]
            0xB9420824u, // ldr  w4, [x1, #520]
            0xB9421022u, // ldr  w2, [x1, #528]
            0xB9421420u, // ldr  w0, [x1, #532]
            0xB9421827u, // ldr  w7, [x1, #536]
            0xD65F03C0u, // ret
        };
        std::memcpy(prog.data() + fn_off, stock_fn, sizeof(stock_fn));

        // Place caller at +0x400: bl +0x400 (imm26 = 0x100), rev x19, x21, and x19, x19, #0xffffffffffffff
        const uint32_t caller_off = 0x400;
        exopatch::write_le32(prog.data() + caller_off + 0, 0x94000100u); // bl 0x800
        exopatch::write_le32(prog.data() + caller_off + 4, 0xDAC00EB3u); // rev x19, x21
        exopatch::write_le32(prog.data() + caller_off + 8, 0x9240DE73u); // and x19, x19, #0xffffffffffffff

        const int bound = LZ4_compressBound(static_cast<int>(prog.size()));
        std::vector<uint8_t> comp(static_cast<size_t>(bound));
        const int comp_sz = LZ4_compress_HC(
            reinterpret_cast<const char*>(prog.data()),
            reinterpret_cast<char*>(comp.data()),
            static_cast<int>(prog.size()),
            bound,
            LZ4HC_CLEVEL_MAX
        );
        assert(comp_sz > 0);
        // Add 64 bytes of slack as real unpatched GetDeviceId compresses slightly larger than NOPs
        const uint32_t slot_lz4_sz = static_cast<uint32_t>(comp_sz);

        // Wait: ensure LZ4 stream ends cleanly at slot_lz4_sz (exact compressed size)
        const uint32_t lz4_off = 0x1000;
        std::vector<uint8_t> exo(lz4_off + slot_lz4_sz + 0x100, 0);
        // UncompressAndExecute prologue at 0x1B8:
        // stp x29, x30, [sp, #-16]!
        // movz x3, #slot_lz4_sz
        // movz x1, #0xd800
        // adrp x2, 0x40031000 (pc=0x400301c4 -> +1 page -> immlo=1, immhi=0 -> 0xB0000002)
        // add  x2, x2, #0
        // movz x0, #0x0800
        // movk x0, #0x7c01, lsl #16
        // bl   +0x100
        exopatch::write_le32(exo.data() + 0x1B8, 0xA9BF7BFDu);
        exopatch::write_le32(exo.data() + 0x1BC, 0xD2800003u | ((slot_lz4_sz & 0xFFFFu) << 5));
        exopatch::write_le32(exo.data() + 0x1C0, 0xD29B0001u);
        exopatch::write_le32(exo.data() + 0x1C4, 0xB0000002u);
        exopatch::write_le32(exo.data() + 0x1C8, 0x91000042u);
        exopatch::write_le32(exo.data() + 0x1CC, 0xD2810000u);
        exopatch::write_le32(exo.data() + 0x1D0, 0xF2AF8020u);
        exopatch::write_le32(exo.data() + 0x1D4, 0x94000040u);
        // Make sure lz4_size >= 0x1000 for sanity check in locate_loader_program_lz4:
        // Add pseudo-random non-compressible padding to prog if comp_sz < 0x1000
        if (slot_lz4_sz < 0x1000) {
            uint32_t lcg = 0x12345678u;
            for (size_t i = 0x900; i < prog.size(); i += 4) {
                lcg = lcg * 1664525u + 1013904223u;
                exopatch::write_le32(prog.data() + i, lcg);
            }
            const int comp_sz2 = LZ4_compress_HC(
                reinterpret_cast<const char*>(prog.data()),
                reinterpret_cast<char*>(comp.data()),
                static_cast<int>(prog.size()),
                bound,
                LZ4HC_CLEVEL_MAX
            );
            assert(comp_sz2 >= 0x1000);
            exo.assign(lz4_off + static_cast<size_t>(comp_sz2) + 0x100, 0);
            exopatch::write_le32(exo.data() + 0x1B8, 0xA9BF7BFDu);
            exopatch::write_le32(exo.data() + 0x1BC, 0xD2800003u | ((static_cast<uint32_t>(comp_sz2) & 0xFFFFu) << 5));
            exopatch::write_le32(exo.data() + 0x1C0, 0xD29B0001u);
            exopatch::write_le32(exo.data() + 0x1C4, 0xB0000002u);
            exopatch::write_le32(exo.data() + 0x1C8, 0x91000042u);
            exopatch::write_le32(exo.data() + 0x1CC, 0xD2810000u);
            exopatch::write_le32(exo.data() + 0x1D0, 0xF2AF8020u);
            exopatch::write_le32(exo.data() + 0x1D4, 0x94000040u);
            std::memcpy(exo.data() + lz4_off, comp.data(), static_cast<size_t>(comp_sz2));
        } else {
            std::memcpy(exo.data() + lz4_off, comp.data(), slot_lz4_sz);
        }
        std::memcpy(exo.data() + exo.size() - 4, "LENY", 4);

        // Wrap inside PK31 + FSS0 package3
        std::vector<uint8_t> pkg3(0x48000 + exo.size() + 0x100, 0xCC);
        std::memcpy(pkg3.data() + 0x00, "PK31", 4);
        exopatch::write_le32(pkg3.data() + 0x04, 0x20);
        std::memcpy(pkg3.data() + 0x20, "FSS0", 4);
        exopatch::write_le32(pkg3.data() + 0x24, 0x800000);
        exopatch::write_le32(pkg3.data() + 0x2C, 0x40);
        exopatch::write_le32(pkg3.data() + 0x30, 1);
        pkg3[0x35] = 0; pkg3[0x36] = 5; pkg3[0x37] = 23;
        pkg3[0x39] = 2; pkg3[0x3A] = 12; pkg3[0x3B] = 1;
        exopatch::write_le32(pkg3.data() + 0x3C, 0x4E3F3703u);

        uint8_t* ent = pkg3.data() + 0x40;
        exopatch::write_le32(ent + 0x00, 0x48000);
        exopatch::write_le32(ent + 0x04, static_cast<uint32_t>(exo.size()));
        ent[0x08] = 1;
        std::memset(ent + 0x10, 0, 16);
        std::memcpy(ent + 0x10, "exosphere", 9);
        std::memcpy(pkg3.data() + 0x48000, exo.data(), exo.size());

        std::vector<uint8_t> out_exo;
        exopatch::Package3Info info{};
        uint32_t patched_off = 0, old_lz4 = 0, new_lz4 = 0;
        std::string err;
        const bool ok = exopatch::build_patched_exosphere_from_package3(
            pkg3, TEST_ID_56, out_exo, info, patched_off, old_lz4, new_lz4, err);
        if (!ok) {
            std::fprintf(stderr, "Test 3 failed: %s\n", err.c_str());
            return 1;
        }
        assert(patched_off == fn_off);
        std::printf("[PASS] End-to-end package3 patch + RAM LZ4 round-trip self-test\n");
    }

    // 4. Test hekate_ipl.ini secmon repair
    {
        std::string ini =
            "[config]\nautoboot=0\n\n"
            "[CFW - sysMMC]\nfss0=atmosphere/package3\nemummc_force_disable=1\n\n"
            "[CFW - emuMMC]\nfss0=atmosphere/package3\nemummcforce=1\n\n"
            "[Stock - sysMMC]\nfss0=atmosphere/package3\nstock=1\nemummc_force_disable=1\n";
        bool modified = false;
        exopatch::ensure_hekate_ini_secmon(ini, modified);
        assert(modified);
        assert(ini.find("[CFW - sysMMC]\nfss0=atmosphere/package3\nsecmon=atmosphere/exosphere.bin\n") != std::string::npos);
        assert(ini.find("[CFW - emuMMC]\nfss0=atmosphere/package3\nemummcforce=1\n") != std::string::npos);
        assert(ini.find("[Stock - sysMMC]\nfss0=atmosphere/package3\nstock=1\n") != std::string::npos);
        std::printf("[PASS] hekate_ipl.ini auto-repair\n");
    }

    std::printf("All unit tests passed!\n");
    return 0;
}
