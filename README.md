# Exosphere Patcher

[![Build Switch NRO](https://github.com/ADELETED1337/exosphere-patcher/actions/workflows/build.yml/badge.svg)](https://github.com/ADELETED1337/exosphere-patcher/actions/workflows/build.yml)
[![License: GPL v2](https://img.shields.io/badge/License-GPL_v2-blue.svg)](LICENSE)

**Exosphere Patcher** is a standalone Nintendo Switch homebrew (`.nro`) that patches `ams::fuse::GetDeviceId()` directly inside `sdmc:/atmosphere/package3` and writes a version-matched `sdmc:/atmosphere/exosphere.bin` on the console — **no PC or source recompilation required** when updating Atmosphère.

---

## Why?

When running a console with a transplanted/recovered `PRODINFO` partition (following [Averne's writeup](https://averne.github.io/posts/250529_busehac-mount/busehac-mount.html#addendum-flashing-another-consoles-prodinfo)), Atmosphère's Secure Monitor (`exosphere`) must return the matching 56-bit `DeviceId` from `ams::fuse::GetDeviceId()` and be loaded via `secmon=atmosphere/exosphere.bin` in Hekate.

Because `exosphere.bin` must always match the exact `package3` version installed on the SD card, updating Atmosphère on the Switch (e.g., via AIO-Switch-Updater) previously broke boot until `exosphere` was recompiled on a PC. **Exosphere Patcher** automates the entire update directly on the console in under a second.

---

## Key Features

- **Zero Hardcoded Offsets (Future-Proof):**
  1. Parses `PK31` + `FSS0` headers dynamically from `sdmc:/atmosphere/package3` and extracts the embedded `exosphere` image.
  2. Tracks AArch64 registers across `ams::secmon::loader::UncompressAndExecute()` to locate `SecmonProgramLz4` and its compressed size immediate (`x3`).
  3. Decompresses `SecmonProgramLz4` using an exact replica of Atmosphère's `Lz4Uncompressor`.
  4. Locates `ams::fuse::GetDeviceId()` via a dual caller + callee instruction lock (`DecryptDeviceUniqueData` `0x00FFFFFFFFFFFFFF` mask + Tegra fuse register offsets `+0x204..+0x218`), injects the 56-bit return stub, and recompresses with `LZ4-HC` (`LZ4HC_CLEVEL_MAX`).
- **Built-in RAM Self-Test:** Re-runs the full `loader_stub` relocation + LZ4 decompression pass in memory and validates the patched stub before writing atomically to `sdmc:/atmosphere/exosphere.bin`.
- **Automatic `DeviceId` Detection & Caching:** Resolves your 56-bit `DeviceId` automatically in priority order:
  1. `sdmc:/switch/exosphere_patcher/device_id.txt` (accepts `0x0011223344556677`, `11223344556677`, or full `NX0011223344556677-0` format — leading byte is masked automatically)
  2. `sdmc:/switch/exosphere_patcher/PRODINFO` or `sdmc:/PRODINFO` (decrypted `CAL0` image — supports both `EccB233DeviceCertificate` and `Rsa2048DeviceCertificate`)
  3. `set:cal` calibration service (`setcalGetDeviceId`)
  4. Active TZRAM Secure Monitor via `spl:` (`splGetConfig(SplConfigItem_DeviceId)`) — works seamlessly right after downloading an Atmosphère update before rebooting!
  - Once detected, the 56-bit ID is cached to `sdmc:/switch/exosphere_patcher/device_id.txt` for future updates.
- **Automatic `hekate_ipl.ini` Repair:** Checks `sdmc:/bootloader/hekate_ipl.ini` and restores `secmon=atmosphere/exosphere.bin` right after `fss0=atmosphere/package3` in `sysMMC` CFW entries if an updater pack overwrote it (leaving `emuMMC` and `Stock` entries untouched).

---

## Usage (EN / FR)

### English
1. Copy `exosphere_patcher.nro` to `sd:/switch/exosphere_patcher/exosphere_patcher.nro`.
2. Whenever you update Atmosphère on your console **before rebooting**, launch **Exosphere Patcher** from the Homebrew Menu.
3. Wait ~0.2s for the green `SYNC COMPLETE!` banner, exit with `+`, and reboot normally!

### Français
1. Copie `exosphere_patcher.nro` dans `sd:/switch/exosphere_patcher/exosphere_patcher.nro`.
2. Après chaque mise à jour d'Atmosphère sur la console (**avant de redémarrer**), lance simplement **Exosphere Patcher** depuis le Homebrew Menu.
3. Le patch, l'auto-test LZ4 et la vérification de `hekate_ipl.ini` se font automatiquement dès l'ouverture : quitte avec `+` et redémarre !

---

## Building from Source

Requires [devkitPro](https://devkitpro.org/) with `devkitA64`, `libnx`, and `switch-lz4`:

```bash
dkp-pacman -S switch-dev switch-lz4
make -j$(nproc)
```

Output binary: `out/exosphere_patcher.nro`.

### Running Host Unit Tests

```bash
g++ -std=gnu++20 -O2 -Wall -Wextra -Werror -Isource tests/test_patcher.cpp -llz4 -o build_test
./build_test
```

---

## Credits & License

- **[Atmosphère-NX](https://github.com/Atmosphere-NX/Atmosphere)** (SciresM & contributors) for `exosphere`, `PK31`/`FSS0`, and `secmon_loader_uncompress.cpp`.
- **[Averne](https://averne.github.io/posts/250529_busehac-mount/busehac-mount.html#addendum-flashing-another-consoles-prodinfo)** for documenting the 56-bit `GetDeviceId()` behavior and `secmon` setup.
- Licensed under **GNU General Public License v2.0** ([LICENSE](LICENSE)).
