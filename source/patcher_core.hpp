/*
 * Exosphere Patcher - On-console Atmosphere package3 -> exosphere.bin patcher
 * Copyright (c) 2026
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */
#pragma once

#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <lz4hc.h>

namespace exopatch {

constexpr uint64_t LOADER_BASE_ADDR = 0x40030000ULL;
constexpr uint64_t DEVICE_ID_56_MASK = 0x00FFFFFFFFFFFFFFULL;

struct Package3Info {
    uint8_t  ams_major = 0;
    uint8_t  ams_minor = 0;
    uint8_t  ams_micro = 0;
    uint8_t  hos_major = 0;
    uint8_t  hos_minor = 0;
    uint8_t  hos_micro = 0;
    uint32_t git_rev   = 0;
    uint32_t exo_off   = 0;
    uint32_t exo_size  = 0;
};

struct LoaderLayout {
    uint32_t lz4_file_off     = 0;
    uint32_t lz4_size         = 0;
    uint32_t max_dst_size     = 0;
    uint32_t x3_movz_file_off = 0;
    uint32_t x3_movk_file_off = 0xFFFFFFFFu;
    bool     x3_is_64bit      = true;
};

inline uint32_t read_le32(const uint8_t* p) {
    uint32_t v = 0;
    std::memcpy(&v, p, sizeof(v));
    return v;
}

inline void write_le32(uint8_t* p, uint32_t v) {
    std::memcpy(p, &v, sizeof(v));
}

inline int64_t sign_extend(uint64_t val, unsigned bits) {
    const uint64_t shift = 64 - bits;
    return static_cast<int64_t>(val << shift) >> shift;
}

// Parse a hex DeviceId string (accepts "0x0011223344556677", "11223344556677", or "NX0011223344556677-0")
// and mask off the leading byte to yield the 56-bit value expected by ams::fuse::GetDeviceId().
inline bool parse_device_id_text(const std::string& raw_text, uint64_t& out_id_56) {
    std::string s;
    for (char ch : raw_text) {
        if (!std::isspace(static_cast<unsigned char>(ch))) {
            s.push_back(ch);
        } else if (!s.empty()) {
            break;
        }
    }
    if (s.size() >= 2 && (s.rfind("NX", 0) == 0 || s.rfind("nx", 0) == 0)) {
        s = s.substr(2);
    }
    const size_t dash = s.find('-');
    if (dash != std::string::npos) {
        s = s.substr(0, dash);
    }
    if (s.empty()) return false;

    char* endptr = nullptr;
    const unsigned long long val = std::strtoull(s.c_str(), &endptr, 16);
    if (endptr == nullptr || *endptr != '\0' || val == 0) {
        return false;
    }
    out_id_56 = static_cast<uint64_t>(val) & DEVICE_ID_56_MASK;
    return out_id_56 != 0;
}

// Extract the 56-bit DeviceId from a decrypted CAL0 PRODINFO image
// Checks EccB233DeviceCertificate (0x480 + 0xC4) and Rsa2048DeviceCertificate (0x3FC0..0x4200)
inline bool extract_device_id_from_cal0(const uint8_t* data, size_t size, uint64_t& out_id_56) {
    if (size < 0x610 || std::memcmp(data, "CAL0", 4) != 0) {
        return false;
    }

    auto try_parse_nx_tag_at = [&](size_t off) -> bool {
        if (off + 20 > size) return false;
        if (data[off] != 'N' || data[off + 1] != 'X' || data[off + 18] != '-') {
            return false;
        }
        for (size_t i = 2; i < 18; ++i) {
            if (!std::isxdigit(static_cast<unsigned char>(data[off + i]))) {
                return false;
            }
        }
        std::string hex_str(reinterpret_cast<const char*>(data + off + 2), 16);
        return parse_device_id_text(hex_str, out_id_56);
    };

    // 1. EccB233DeviceCertificate subject ("NX0011223344556677-X" at 0x480 + 0xC4 = 0x544)
    if (try_parse_nx_tag_at(0x480 + 0xC4)) {
        return true;
    }

    // 2. Rsa2048DeviceCertificate (0x3FC0..0x4200 on newer/OLED units)
    if (size >= 0x4200) {
        for (size_t off = 0x3FC0; off + 20 <= 0x4200; ++off) {
            if (try_parse_nx_tag_at(off)) {
                return true;
            }
        }
    }

    return false;
}

// 1. Extract exosphere.bin from Atmosphere package3 (PK31 + FSS0)
inline bool extract_exosphere_from_package3(
    const std::vector<uint8_t>& pkg3,
    std::vector<uint8_t>& out_exo,
    Package3Info& out_info,
    std::string& err
) {
    if (pkg3.size() < 0x800) {
        err = "package3 is too small (< 0x800 bytes)";
        return false;
    }
    if (std::memcmp(pkg3.data(), "PK31", 4) != 0) {
        err = "PK31 magic not found in package3";
        return false;
    }

    const uint32_t meta_off = read_le32(pkg3.data() + 0x04);
    if (meta_off + 0x20 > pkg3.size() || std::memcmp(pkg3.data() + meta_off, "FSS0", 4) != 0) {
        err = "FSS0 header not found in package3";
        return false;
    }

    const uint32_t cnt_off   = read_le32(pkg3.data() + meta_off + 0x0C);
    const uint32_t cnt_count = read_le32(pkg3.data() + meta_off + 0x10);

    out_info.hos_micro = pkg3[meta_off + 0x15];
    out_info.hos_minor = pkg3[meta_off + 0x16];
    out_info.hos_major = pkg3[meta_off + 0x17];

    out_info.ams_micro = pkg3[meta_off + 0x19];
    out_info.ams_minor = pkg3[meta_off + 0x1A];
    out_info.ams_major = pkg3[meta_off + 0x1B];

    out_info.git_rev   = read_le32(pkg3.data() + meta_off + 0x1C);

    if (cnt_count > 64 || cnt_off + cnt_count * 0x20 > pkg3.size()) {
        err = "Invalid FSS0 content table bounds";
        return false;
    }

    for (uint32_t i = 0; i < cnt_count; ++i) {
        const uint8_t* entry = pkg3.data() + cnt_off + i * 0x20;
        const uint32_t c_off  = read_le32(entry + 0x00);
        const uint32_t c_size = read_le32(entry + 0x04);
        const uint8_t  c_type = entry[0x08];
        const char*    c_name = reinterpret_cast<const char*>(entry + 0x10);

        if (c_type == 1 && std::strncmp(c_name, "exosphere", 16) == 0) {
            if (c_size < 0x400 || c_off + c_size > pkg3.size()) {
                err = "Invalid exosphere segment bounds in package3";
                return false;
            }
            if (std::memcmp(pkg3.data() + c_off + c_size - 4, "LENY", 4) != 0) {
                err = "Missing trailing LENY marker in exosphere segment";
                return false;
            }
            out_info.exo_off  = c_off;
            out_info.exo_size = c_size;
            out_exo.assign(pkg3.begin() + c_off, pkg3.begin() + c_off + c_size);
            return true;
        }
    }

    err = "exosphere content entry not found in package3";
    return false;
}

// 2. Locate SecmonProgramLz4 inside loader_stub by decoding UncompressAndExecute()
inline bool locate_loader_program_lz4(
    const std::vector<uint8_t>& exo,
    LoaderLayout& out_layout,
    std::string& err
) {
    if (exo.size() < 0x500 || std::memcmp(exo.data() + exo.size() - 4, "LENY", 4) != 0) {
        err = "Invalid exosphere binary (size or LENY footer)";
        return false;
    }

    const uint32_t scan_end = (exo.size() < 0x800) ? static_cast<uint32_t>(exo.size() - 4) : 0x800u;

    uint64_t regs[32] = {};
    uint32_t x3_movz_off = 0xFFFFFFFFu;
    uint32_t x3_movk_off = 0xFFFFFFFFu;
    bool     x3_is_64    = true;

    for (uint32_t off = 0; off + 4 <= scan_end; off += 4) {
        const uint32_t insn = read_le32(exo.data() + off);
        const uint64_t pc   = LOADER_BASE_ADDR + off;

        // Reset register state on function prologue: stp x29, x30, [sp, #-imm]!
        if ((insn & 0xFFC07FFF) == 0xA9807BFD) {
            std::memset(regs, 0, sizeof(regs));
            x3_movz_off = 0xFFFFFFFFu;
            x3_movk_off = 0xFFFFFFFFu;
            continue;
        }

        // MOVZ Rd/Wd, #imm16, LSL #(hw*16)
        if ((insn & 0x7F800000) == 0x52800000) {
            const bool     sf    = (insn >> 31) != 0;
            const uint32_t hw    = (insn >> 21) & 0x3;
            const uint64_t imm16 = (insn >> 5) & 0xFFFF;
            const uint32_t rd    = insn & 0x1F;
            if (!sf && hw >= 2) continue;
            regs[rd] = imm16 << (hw * 16);
            if (rd == 3 && hw == 0) {
                x3_movz_off = off;
                x3_movk_off = 0xFFFFFFFFu;
                x3_is_64    = sf;
            }
            continue;
        }

        // MOVK Rd/Wd, #imm16, LSL #(hw*16)
        if ((insn & 0x7F800000) == 0x72800000) {
            const bool     sf    = (insn >> 31) != 0;
            const uint32_t hw    = (insn >> 21) & 0x3;
            const uint64_t imm16 = (insn >> 5) & 0xFFFF;
            const uint32_t rd    = insn & 0x1F;
            if (!sf && hw >= 2) continue;
            const uint64_t mask = ~(0xFFFFULL << (hw * 16));
            regs[rd] = (regs[rd] & mask) | (imm16 << (hw * 16));
            if (!sf) regs[rd] &= 0xFFFFFFFFULL;
            if (rd == 3 && hw == 1) {
                x3_movk_off = off;
            }
            continue;
        }

        // ADRP Rd, page
        if ((insn & 0x9F000000) == 0x90000000) {
            const uint64_t immlo = (insn >> 29) & 0x3;
            const uint64_t immhi = (insn >> 5) & 0x7FFFF;
            const int64_t  rel   = sign_extend((immhi << 2) | immlo, 21) << 12;
            const uint32_t rd    = insn & 0x1F;
            regs[rd] = (pc & ~0xFFFULL) + static_cast<uint64_t>(rel);
            continue;
        }

        // ADD Rd, Rn, #imm12
        if ((insn & 0x7F800000) == 0x11000000) {
            const uint32_t sh    = (insn >> 22) & 0x1;
            const uint64_t imm12 = (insn >> 10) & 0xFFF;
            const uint32_t rn    = (insn >> 5) & 0x1F;
            const uint32_t rd    = insn & 0x1F;
            if (rn < 31 && rd < 31) {
                regs[rd] = regs[rn] + (imm12 << (sh ? 12 : 0));
            }
            continue;
        }

        // BL Uncompress(dst=x0, dst_size=x1, src=x2, src_size=x3)
        if ((insn & 0xFC000000) == 0x94000000) {
            if ((regs[0] >> 16) == 0x7C01 &&
                regs[2] > LOADER_BASE_ADDR + 0x200 &&
                regs[3] >= 0x1000 &&
                x3_movz_off != 0xFFFFFFFFu) {

                const uint64_t file_off = regs[2] - LOADER_BASE_ADDR;
                if (file_off + regs[3] <= exo.size() - 4) {
                    out_layout.lz4_file_off     = static_cast<uint32_t>(file_off);
                    out_layout.lz4_size         = static_cast<uint32_t>(regs[3]);
                    out_layout.max_dst_size     = static_cast<uint32_t>(regs[1]);
                    out_layout.x3_movz_file_off = x3_movz_off;
                    out_layout.x3_movk_file_off = x3_movk_off;
                    out_layout.x3_is_64bit      = x3_is_64;
                    return true;
                }
            }
        }
    }

    err = "Could not locate SecmonProgramLz4 inside loader_stub";
    return false;
}

// 3. Exact replica of Atmosphere's secmon_loader_uncompress.cpp
inline bool ams_lz4_decompress(
    const uint8_t* src,
    size_t src_size,
    size_t max_dst_size,
    std::vector<uint8_t>& out_dst,
    std::string& err
) {
    out_dst.clear();
    out_dst.reserve(max_dst_size ? max_dst_size : 0x10000);

    size_t src_off = 0;

    auto read_byte = [&](uint8_t& b) -> bool {
        if (src_off >= src_size) return false;
        b = src[src_off++];
        return true;
    };

    auto get_copy_size = [&](uint8_t ctrl, size_t& out_sz) -> bool {
        out_sz = ctrl;
        if (ctrl >= 0xF) {
            uint8_t ext = 0;
            do {
                if (!read_byte(ext)) return false;
                out_sz += ext;
            } while (ext == 0xFF);
        }
        return true;
    };

    while (true) {
        uint8_t control = 0;
        if (!read_byte(control)) {
            err = "Truncated LZ4 stream at control byte";
            return false;
        }

        size_t lit_len = 0;
        if (!get_copy_size(control >> 4, lit_len)) {
            err = "Invalid LZ4 literal length";
            return false;
        }

        if (src_off + lit_len > src_size) {
            err = "LZ4 literal read out of bounds";
            return false;
        }
        if (max_dst_size > 0 && out_dst.size() + lit_len > max_dst_size) {
            err = "LZ4 literal exceeds TZRAM buffer capacity";
            return false;
        }

        out_dst.insert(out_dst.end(), src + src_off, src + src_off + lit_len);
        src_off += lit_len;

        if (src_off >= src_size) {
            break;
        }

        uint8_t off_lo = 0, off_hi = 0;
        if (!read_byte(off_lo) || !read_byte(off_hi)) {
            err = "Truncated LZ4 match offset";
            return false;
        }
        const uint16_t wide_offset = static_cast<uint16_t>(off_lo) | (static_cast<uint16_t>(off_hi) << 8);
        if (wide_offset == 0 || wide_offset > out_dst.size()) {
            err = "LZ4 backward offset out of range";
            return false;
        }

        size_t match_extra = 0;
        if (!get_copy_size(control & 0xF, match_extra)) {
            err = "Invalid LZ4 match length";
            return false;
        }

        const size_t match_len = match_extra + 4;
        if (max_dst_size > 0 && out_dst.size() + match_len > max_dst_size) {
            err = "LZ4 match exceeds TZRAM buffer capacity";
            return false;
        }

        for (size_t i = 0; i < match_len; ++i) {
            const uint8_t b = out_dst[out_dst.size() - wide_offset];
            out_dst.push_back(b);
        }
    }

    return true;
}

inline bool decode_patched_stub(const uint8_t* code, uint64_t& out_id) {
    const uint32_t w0 = read_le32(code + 0);
    const uint32_t w1 = read_le32(code + 4);
    const uint32_t w2 = read_le32(code + 8);
    const uint32_t w3 = read_le32(code + 12);
    const uint32_t w4 = read_le32(code + 16);

    if ((w0 & 0xFFE0001F) == 0xD2800000 &&
        (w1 & 0xFFE0001F) == 0xF2A00000 &&
        (w2 & 0xFFE0001F) == 0xF2C00000 &&
        (w3 & 0xFFE0001F) == 0xF2E00000 &&
        w4 == 0xD65F03C0) {
        out_id = (static_cast<uint64_t>((w0 >> 5) & 0xFFFF) <<  0) |
                 (static_cast<uint64_t>((w1 >> 5) & 0xFFFF) << 16) |
                 (static_cast<uint64_t>((w2 >> 5) & 0xFFFF) << 32) |
                 (static_cast<uint64_t>((w3 >> 5) & 0xFFFF) << 48);
        return true;
    }
    return false;
}

// 4. Find ams::fuse::GetDeviceId() via dual caller+callee lock and patch in-place
inline bool patch_get_device_id_in_program(
    std::vector<uint8_t>& prog,
    uint64_t target_id_56,
    uint32_t& out_fn_off,
    bool& out_already_patched,
    std::string& err
) {
    target_id_56 &= DEVICE_ID_56_MASK;
    if (target_id_56 == 0) {
        err = "Target 56-bit DeviceId cannot be zero";
        return false;
    }
    out_already_patched = false;

    uint32_t verified_fn_off  = 0xFFFFFFFFu;
    uint32_t verified_ret_idx = 0;

    // Scan for `and xN, xM, #0x00ffffffffffffff` in DecryptDeviceUniqueData
    for (uint32_t off = 24; off + 16 <= prog.size(); off += 4) {
        const uint32_t insn = read_le32(prog.data() + off);
        if ((insn & 0xFFFFFC00) != 0x9240DC00) {
            continue;
        }

        for (int32_t d = -24; d <= 8; d += 4) {
            const int64_t call_off = static_cast<int64_t>(off) + d;
            if (call_off < 0 || static_cast<size_t>(call_off + 4) > prog.size()) continue;

            const uint32_t bl_insn = read_le32(prog.data() + call_off);
            if ((bl_insn & 0xFC000000) != 0x94000000) continue;

            const int64_t rel26  = sign_extend(bl_insn & 0x03FFFFFF, 26) * 4;
            const int64_t fn_off = call_off + rel26;
            if (fn_off < 0 || static_cast<size_t>(fn_off + 20) > prog.size()) continue;

            const uint8_t* fn_ptr = prog.data() + fn_off;

            uint64_t existing_id = 0;
            if (decode_patched_stub(fn_ptr, existing_id)) {
                verified_fn_off     = static_cast<uint32_t>(fn_off);
                verified_ret_idx    = 4;
                out_already_patched = (existing_id == target_id_56);
                break;
            }

            int fuse_reg_hits = 0;
            bool has_lot1_reg = false;
            uint32_t ret_idx  = 0;
            const uint32_t max_insns = static_cast<uint32_t>((prog.size() - fn_off) / 4);
            const uint32_t scan_lim  = (max_insns < 48) ? max_insns : 48u;

            for (uint32_t k = 0; k < scan_lim; ++k) {
                const uint32_t w = read_le32(fn_ptr + k * 4);
                if (w == 0xD65F03C0) {
                    ret_idx = k;
                    break;
                }
                const uint32_t ldr_masked = w & 0xFFFFFC00;
                if (ldr_masked == 0xB9420400 || // FUSE_OPT_FAB_CODE     (+0x204)
                    ldr_masked == 0xB9420800 || // FUSE_OPT_LOT_CODE_0   (+0x208)
                    ldr_masked == 0xB9421000 || // FUSE_OPT_WAFER_ID     (+0x210)
                    ldr_masked == 0xB9421400 || // FUSE_OPT_X_COORDINATE (+0x214)
                    ldr_masked == 0xB9421800) { // FUSE_OPT_Y_COORDINATE (+0x218)
                    ++fuse_reg_hits;
                }
                if (ldr_masked == 0xB9420C00) { // FUSE_OPT_LOT_CODE_1 (+0x20C -> GetEcid only)
                    has_lot1_reg = true;
                }
            }

            if (ret_idx >= 5 && fuse_reg_hits >= 3 && !has_lot1_reg) {
                verified_fn_off  = static_cast<uint32_t>(fn_off);
                verified_ret_idx = ret_idx;
                break;
            }
        }

        if (verified_fn_off != 0xFFFFFFFFu) {
            break;
        }
    }

    if (verified_fn_off == 0xFFFFFFFFu) {
        err = "Could not verify ams::fuse::GetDeviceId() signature in program image";
        return false;
    }

    uint8_t* dst = prog.data() + verified_fn_off;
    const uint32_t w0 = 0xD2800000u | (static_cast<uint32_t>((target_id_56 >>  0) & 0xFFFF) << 5);
    const uint32_t w1 = 0xF2A00000u | (static_cast<uint32_t>((target_id_56 >> 16) & 0xFFFF) << 5);
    const uint32_t w2 = 0xF2C00000u | (static_cast<uint32_t>((target_id_56 >> 32) & 0xFFFF) << 5);
    const uint32_t w3 = 0xF2E00000u | (static_cast<uint32_t>((target_id_56 >> 48) & 0xFFFF) << 5);
    const uint32_t w4 = 0xD65F03C0u;

    write_le32(dst +  0, w0);
    write_le32(dst +  4, w1);
    write_le32(dst +  8, w2);
    write_le32(dst + 12, w3);
    write_le32(dst + 16, w4);

    for (uint32_t k = 5; k <= verified_ret_idx; ++k) {
        write_le32(dst + k * 4, 0xD503201Fu);
    }

    out_fn_off = verified_fn_off;
    return true;
}

// 5. Recompress, update loader_stub in-place, and run full self-verification
inline bool build_patched_exosphere_from_package3(
    const std::vector<uint8_t>& pkg3,
    uint64_t target_id_56,
    std::vector<uint8_t>& out_patched_exo,
    Package3Info& out_pkg_info,
    uint32_t& out_fn_off,
    uint32_t& out_old_lz4_size,
    uint32_t& out_new_lz4_size,
    std::string& err
) {
    target_id_56 &= DEVICE_ID_56_MASK;

    if (!extract_exosphere_from_package3(pkg3, out_patched_exo, out_pkg_info, err)) {
        return false;
    }

    LoaderLayout layout{};
    if (!locate_loader_program_lz4(out_patched_exo, layout, err)) {
        return false;
    }
    out_old_lz4_size = layout.lz4_size;

    std::vector<uint8_t> prog;
    if (!ams_lz4_decompress(
            out_patched_exo.data() + layout.lz4_file_off,
            layout.lz4_size,
            layout.max_dst_size,
            prog,
            err)) {
        return false;
    }

    bool already_patched = false;
    if (!patch_get_device_id_in_program(prog, target_id_56, out_fn_off, already_patched, err)) {
        return false;
    }

    const int max_cap = LZ4_compressBound(static_cast<int>(prog.size()));
    std::vector<uint8_t> compressed(static_cast<size_t>(max_cap));
    const int comp_sz = LZ4_compress_HC(
        reinterpret_cast<const char*>(prog.data()),
        reinterpret_cast<char*>(compressed.data()),
        static_cast<int>(prog.size()),
        max_cap,
        LZ4HC_CLEVEL_MAX
    );

    if (comp_sz <= 0) {
        err = "LZ4-HC compression failed";
        return false;
    }
    if (static_cast<uint32_t>(comp_sz) > layout.lz4_size) {
        err = "Patched LZ4 stream exceeds original SecmonProgramLz4 slot";
        return false;
    }
    out_new_lz4_size = static_cast<uint32_t>(comp_sz);

    if (out_new_lz4_size > 0xFFFF && layout.x3_movk_file_off == 0xFFFFFFFFu) {
        err = "LZ4 size > 64 KiB without MOVK instruction in loader_stub";
        return false;
    }

    std::memcpy(out_patched_exo.data() + layout.lz4_file_off, compressed.data(), out_new_lz4_size);
    if (out_new_lz4_size < layout.lz4_size) {
        std::memset(
            out_patched_exo.data() + layout.lz4_file_off + out_new_lz4_size,
            0,
            layout.lz4_size - out_new_lz4_size
        );
    }

    const uint32_t movz_base = layout.x3_is_64bit ? 0xD2800003u : 0x52800003u;
    write_le32(
        out_patched_exo.data() + layout.x3_movz_file_off,
        movz_base | ((out_new_lz4_size & 0xFFFFu) << 5)
    );
    if (layout.x3_movk_file_off != 0xFFFFFFFFu) {
        const uint32_t movk_base = layout.x3_is_64bit ? 0xF2A00003u : 0x72A00003u;
        write_le32(
            out_patched_exo.data() + layout.x3_movk_file_off,
            movk_base | (((out_new_lz4_size >> 16) & 0xFFFFu) << 5)
        );
    }

    // Full in-RAM round-trip verification before touching SD card
    LoaderLayout verify_layout{};
    if (!locate_loader_program_lz4(out_patched_exo, verify_layout, err)) {
        err = "Self-test failed (loader_stub relocation): " + err;
        return false;
    }
    if (verify_layout.lz4_size != out_new_lz4_size) {
        err = "Self-test failed: updated x3 immediate mismatch";
        return false;
    }

    std::vector<uint8_t> verify_prog;
    if (!ams_lz4_decompress(
            out_patched_exo.data() + verify_layout.lz4_file_off,
            verify_layout.lz4_size,
            verify_layout.max_dst_size,
            verify_prog,
            err)) {
        err = "Self-test failed (LZ4 decompression): " + err;
        return false;
    }
    if (verify_prog != prog) {
        err = "Self-test failed: decompressed program image mismatch";
        return false;
    }

    uint64_t check_id = 0;
    if (!decode_patched_stub(verify_prog.data() + out_fn_off, check_id) || check_id != target_id_56) {
        err = "Self-test failed: patched GetDeviceId() value mismatch";
        return false;
    }

    return true;
}

// 6. Ensure secmon=atmosphere/exosphere.bin is present in sysMMC CFW entries of hekate_ipl.ini
inline bool ensure_hekate_ini_secmon(std::string& ini_content, bool& out_modified) {
    out_modified = false;

    std::vector<std::string> lines;
    const bool crlf = (ini_content.find("\r\n") != std::string::npos);
    size_t pos = 0;
    while (pos <= ini_content.size()) {
        size_t next = ini_content.find('\n', pos);
        if (next == std::string::npos) {
            lines.push_back(ini_content.substr(pos));
            break;
        }
        std::string line = ini_content.substr(pos, next - pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(line);
        pos = next + 1;
        if (pos == ini_content.size()) {
            lines.push_back("");
            break;
        }
    }

    struct Section {
        size_t start_idx;
        size_t end_idx;
        std::string header;
    };
    std::vector<Section> sections;
    for (size_t i = 0; i < lines.size(); ++i) {
        const std::string& l = lines[i];
        if (!l.empty() && l.front() == '[' && l.find(']') != std::string::npos) {
            if (!sections.empty()) sections.back().end_idx = i;
            sections.push_back({i, lines.size(), l});
        }
    }

    for (int s = static_cast<int>(sections.size()) - 1; s >= 0; --s) {
        const auto& sec = sections[s];
        if (sec.header == "[config]") continue;

        bool has_pkg3   = false;
        bool has_secmon = false;
        bool is_stock   = false;
        bool is_emummc  = false;
        bool is_sysmmc  = (sec.header.find("sysMMC") != std::string::npos ||
                           sec.header.find("SYSMMC") != std::string::npos ||
                           sec.header.find("SysMMC") != std::string::npos);
        size_t pkg3_line_idx = sec.start_idx;

        for (size_t i = sec.start_idx + 1; i < sec.end_idx; ++i) {
            const std::string& l = lines[i];
            if (l.rfind("fss0=atmosphere/package3", 0) == 0) {
                has_pkg3 = true;
                pkg3_line_idx = i;
            } else if (l.rfind("secmon=", 0) == 0) {
                has_secmon = true;
            } else if (l.rfind("stock=1", 0) == 0) {
                is_stock = true;
            } else if (l.rfind("emummcforce=1", 0) == 0) {
                is_emummc = true;
            } else if (l.rfind("emummc_force_disable=1", 0) == 0) {
                is_sysmmc = true;
            }
        }

        if (has_pkg3 && is_sysmmc && !is_stock && !is_emummc && !has_secmon) {
            lines.insert(lines.begin() + static_cast<ptrdiff_t>(pkg3_line_idx + 1), "secmon=atmosphere/exosphere.bin");
            out_modified = true;
        }
    }

    if (out_modified) {
        std::string rebuilt;
        const char* nl = crlf ? "\r\n" : "\n";
        for (size_t i = 0; i < lines.size(); ++i) {
            rebuilt += lines[i];
            if (i + 1 < lines.size()) rebuilt += nl;
        }
        ini_content = std::move(rebuilt);
    }

    return true;
}

} // namespace exopatch
