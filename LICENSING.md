# Licensing

**Master Stage Firmware** (the combined work in this repository) is licensed under the **GNU General Public License v3.0 or later (`GPL-3.0-or-later`)** — full text in [`LICENSE`](LICENSE) and [`LICENSES/GPL-3.0-or-later.txt`](LICENSES/GPL-3.0-or-later.txt) — **with the JieLi AC79 SDK Linking Exception** ([`LICENSES/JieLi-SDK-linking-exception.txt`](LICENSES/JieLi-SDK-linking-exception.txt), under GPL-3.0 Section 7) so that compiled firmware packages (`.fwsc` / `.bin`) may legally link JieLi's binary-only Bluetooth MIDI / Wi-Fi libraries (`btctrler.a`, `btstack.a`, `wl_rf_common.a`, etc.).

Original Master Stage source files carry the header:

```c
/* SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-JieLi-SDK-linking-exception */
```

Per **MPL-2.0 Section 3.3 ("Distribution of a Larger Work")**, inherited files from Erik37, `fm1-base`, and `felucca-bsp` retain their original **`MPL-2.0`** license and headers ([`LICENSES/MPL-2.0.txt`](LICENSES/MPL-2.0.txt)).

---

## Component Breakdown

| Component | License | Location |
| --- | --- | --- |
| **Master Stage engines, DSP, UI, SD loader, Arpeggiator/Sequencer & tests** (`eng_organ`, `eng_va`, `eng_fm`, `eng_ep`, `eng_fmdrum`, `stage_fx`, `stage_mix`, `stage_ui_modern`, `sd_*`, `arp_seq`, etc.) | **GPL-3.0-or-later WITH LicenseRef-JieLi-SDK-linking-exception** | `app/dsp/`, `app/stage/`, `app/sd/`, `app/seq/`, `app/tests/`, `docs/`, `tools/` |
| **Erik37 base application & sampler core** (`app.c`, `boot.c`, `ui.c`, `draw.c`, `erk.c`, `erk_modal.c`, etc.) | **MPL-2.0** (combined under MPL-2.0 §3.3) | `app/` |
| **`fm1-base` platform & `felucca-bsp` hardware layer** (chip, board, update loader, packaging, BLE shim) | **MPL-2.0** (and Apache-2.0 on JieLi SDK interface files) | `base/` and `base/bsp/` (see [`base/LICENSING.md`](base/LICENSING.md)) |
| **Fonts** (Barlow Semi Condensed, Cinzel, Libre Caslon Text, Terminus) | **SIL OFL 1.1** | `design/fonts/`, `base/assets/fonts/` |
| **JieLi AC79 SDK files & binary Bluetooth libraries** (`uboot.boot`, `cfg_tool.bin`, `eq_cfg_hw.bin`, `btctrler.a`, `btstack.a`, `wl_rf_common.a`) | **Apache-2.0** (binary-only libs; read from your local SDK checkout at build time, never committed here) | External `AC79_SDK` checkout (covered by the GPL-3.0 §7 Linking Exception) |
| **Salamander Grand Piano V3** (optional legacy FM-1 bank only, not bundled in SMK-37 firmware) | **CC BY 3.0** (Alexander Holm) | `app/assets/erik37.bank` (FM-1 target only) |

---

## Note on Third-Party GPL-3.0 Code & Bluetooth (`ble = true`)

The JieLi SDK Linking Exception applies to the original Master Stage code written by this project's authors. If third-party **pure GPL-3.0** code (without a compatible linking exception) is ever added to a build, distributed binaries containing that code must be compiled with `ble = false` (without JieLi's binary-only Bluetooth libraries) unless the third-party copyright holder also grants a linking exception.
