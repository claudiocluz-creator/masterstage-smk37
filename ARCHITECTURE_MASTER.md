# Master Stage Firmware — Arquitetura Técnica (M-VAVE SMK-37 Pro)

> **Alvo:** M-VAVE SMK-37 Pro / Elite / MKE-P37 — SoC **JieLi AC791N** (`pi32v2`, 320–360 MHz, 1 MiB SPI NOR Flash interna, 512 KiB SRAM interna, sem PSRAM externa)  
> **Base:** [`genkigenki/erik37`](https://github.com/genkigenki/erik37) (`fm1-base` + `felucca-bsp`, MPL-2.0)  
> **Referência de Hardware MicroSD:** [`jvitkauskas/m-bootloader`](https://github.com/jvitkauskas/m-bootloader) (`rust/src/sdboot.rs` e `docs/SPEC.md`)

---

## 1. Auditoria da Base (`erik37`)

### 1.1 Mapa de Diretórios e Responsabilidades

```text
.
├── build.sh                     # Orquestra builds target (pro/elite/mke + fm1) e simuladores host
├── app/                         # Aplicação Erik37 (camada que evoluirá para Master Stage)
│   ├── fm1.toml                 # Manifesto do app (id, USB, ble=false, o2=[], gen=[], words)
│   ├── app.h / app.c            # Contrato com fm1-base, settings, presets, roteamento MIDI/teclas
│   ├── ui.c / draw.c / boot.c   # Interface 240x240, compositor gráfico e animação de boot
│   ├── assets/erik37.bank       # Banco Salamander Grand Piano V3 em Block-ADPCM (392.199 B / ~383 KiB)
│   ├── dsp/
│   │   ├── erk.h / erk.c        # Motor de piano fixed-point 44.1 kHz (20 vozes + 4 dying + 4 rel + 8 pad)
│   │   ├── erk_bank.h           # Header/loader em memória do banco binário ("ERK1")
│   │   ├── erk_codec.h          # Decoder Block-ADPCM (32 amostras em 17 bytes = 4,25 bits/amostra)
│   │   ├── erk_pad.h            # Wavetables 257-pt (16/8/4 harmônicos) da camada Pad Layer
│   │   ├── erk_modal.h/.c       # Protótipo modal (somente host, ERK_MODAL=0 no target)
│   │   └── compat/string.h      # Shim mínimo de <string.h> (toolchain JieLi sem libc headers)
│   ├── tools/gen_assets.py      # Gera erk_bank_data.h, erk_fonts.h e erk_art.h (LZ4) no build
│   └── tests/                   # Suíte de verificação automatizada (run_tests.sh)
├── base/                        # Submódulo fm1-base (branch smk37) — MANTER INTOCADO
│   ├── include/plat.h           # HAL abstrata (teclas, pads RGB, faders, wheels, pedal, store, MIDI, BLE)
│   ├── device/                  # Runtime target (unity.c, main_fm1.c, plat_fm1.c, lcd.c, gfx.c, radio.c, app.ld)
│   ├── ble/                     # Pilha BLE-MIDI / shim RTOS sobre libs binárias Apache-2.0 do AC79 SDK
│   ├── bsp/                     # Submódulo felucca-bsp
│   │   ├── boards/smk37/        # Pinagem SMK-37: fm1_flash_map.h, fm1_lcd_hw.h, fm1_input.h, fm1_adc.h
│   │   ├── chip/                # Drivers AC791N: fm1_flash.h, usb.c, ota.c, fm1_cpu1.h, crt0.S
│   │   └── docs/CPU.md          # Errata crítica do pi32v2 (mul64 + load 16-bit)
│   ├── host/plat_host.c         # Simulador desktop (headless + scriptável + áudio WAV + screenshots)
│   └── tools/build.py           # Compilador principal (clang pi32v2, checks estáticos, empacotamento .fwsc)
├── host/render.c                # Utilitário host para renderização offline de áudio
├── design/                      # Mockups, fontes TTF e scripts de geração visual
└── tools/                       # Pipeline offline de samples (build_bank.py, erkcodec.c, cpu_budget.py)
```

### 1.2 Sistema de Build, Testes de Host e Simulador Desktop

- **Pipeline de Build (`build.sh` → `base/tools/build.py`):**
  - Requer Linux x86-64 ou WSL (ou Docker `JIELI_DOCKER=1`) com `JIELI_TOOLCHAIN` (`pi32v2/bin/clang`), `AC79_SDK` (`uboot.boot`, `cfg_tool.bin`, `eq_cfg_hw.bin`) e Python 3 (Pillow + NumPy).
  - Usa **unity build** (`base/device/unity.c` compilado em `-Os`) para UI/plataforma e compila separadamente em `-O2` os arquivos listados em `o2 = [...]` no `app/fm1.toml` (atualmente `dsp/erk.c`).
  - Executa **verificações estáticas obrigatórias** no disassembly (`erik37.dis`): proibição de acesso direto a endereços ROM, validação de MMIO e detecção de multiplicações `32x32→64` inline ao lado de loads de 16 bits (`mul64_check`).
  - Empacota `app.bin` + `loader/ota.bin` + arquivos SDK em `.fwsc` via `base/tools/fm1pkg_make.py` para instalação segura via Web MIDI/SysEx ou M-Flasher.
- **Testes de Host (`app/tests/run_tests.sh`):**
  - `engine_test.c`: compila `app/dsp/erk.c` nativamente no host (`cc -O2`) contra `app/assets/erik37.bank`, validando DSP sem precisar de hardware.
  - `target_budget.py`: analisa o disassembly `pi32v2` (`erik37.dis`) e calcula % de CPU nos laços quentes em 320 MHz e 240 MHz (falha se pior caso > 75% em 320 MHz).
  - `flash_test.py` + `smk_flash_test.c` + `ldr_test.c`: garantem que `app.bin <= 0x97400`, que nenhuma escrita toca regiões protegidas e que o loader cobre todo o slot de app até `0x9D000`.
  - **Simulador Desktop (`--host`):** gera `app/build/smk37/host/erik37-smk37_host`, que executa o código completo (`app.c` + `ui.c` + `draw.c` + DSP) orientado por scripts (`play.txt`, `screens.txt`), checando estado interno (`app_expect`) e comparando screenshots contra `app/tests/golden/`.

### 1.3 Geração e Carga de Samples Block-ADPCM

1. **Offline (`tools/build_bank.py` + `tools/erkcodec.c`):**
   - Recebe gravações WAV, aplica trim de onset, fold-down mono alinhado em fase, ajuste de decaimento em duas inclinações (`s1`, `s2`, `tk`), nivelamento espectral do loop (`--steady` via STFT para eliminar batimento/"wah"), reamostragem por zona (22,05 / 28 / 32 kHz) e compressão **Block-ADPCM** (`ERK_BLK = 32` amostras em `ERK_BLKB = 17` bytes: 1 byte de cabeçalho `filter << 4 | shift` com 16 preditores de 2ª ordem + 16 bytes de resíduos de 4 bits).
   - Empacota o arquivo binário `ERK1`: `erk_bank_hdr | erk_key[88] | erk_vel[128] | erk_smp[nzones*nlayers] | erk_smp[nrel] | sample_data`.
2. **Embutimento e Runtime (`app/tools/gen_assets.py` → `app/dsp/erk_bank.h`):**
   - Hoje `gen_assets.py` converte `app/assets/erik37.bank` (392 KiB) em um array `static const uint8_t` (`erk_bank_data.h`) residente na Flash XIP.
   - **Ponto arquitetural favorável:** `erk_bank_open(erk_bank *b, const void *img)` aceita qualquer ponteiro linear de memória. Isso permite apontar transparentemente para **Flash XIP** (banco de emergência) ou para um **buffer em SRAM `.pool`** carregado sob demanda do MicroSD.

---

## 2. Pontos Críticos de Hardware: Flash, RAM, CPU e MicroSD

### 2.1 Mapa de Flash (1 MiB SPI NOR) e Áreas Protegidas

Fonte verificada: `base/bsp/boards/smk37/fm1_flash_map.h` e `app/tests/flash_test.py`.

| Faixa de Endereço | Tamanho | Região | Permissão de Escrita | Observação Crítica |
| --- | ---: | --- | --- | --- |
| `0x00000 – 0x03FFF` | 16 KiB | `HEAD` (SPL / Bootloader / config) | **NUNCA** | Protegida por `FL_PROTECTED`; quebra o boot se tocada |
| `0x04000 – 0x9CFFF` | 612 KiB | `FL_APP` (Slot do App / XIP) | Somente Update Loader | Limite real da imagem `.bin`: **`0x97400` (619.520 B / ~605 KiB)** |
| `0x9D000 – 0xAEFFF` | 72 KiB | `FL_DATA` (Objetos A/B `storage.c`) | App (`plat_store_save`) | Settings, calibração de painel, presets/setlists (A/B + CRC) |
| `0xAF000 – 0xAFFFF` | 4 KiB | `FL_DATA` (Owner tag) | App (`storage.c`) | Identifica posse do armazenamento entre firmwares |
| `0xB0000 – 0xBAFFF` | 44 KiB | Stock VM | Não escrita | Mantida intacta |
| `0xBB000 – 0xBFFFF` | 20 KiB | `FL_OTA` (M-UPGRADE staging/record) | Somente `ota.c` / Loader | Retorno ao modo update (`OCT- + OCT+` 5 s) |
| `0xC0000 – 0xC0FFF` | 4 KiB | `BTIF` (Pareamento Bluetooth) | **NUNCA** | Protegida por `FL_PROTECTED` |
| `0xC1000 – 0xC1FFF` | 4 KiB | `USRTRIM` (Calibração `trimdat`) | **NUNCA (somente leitura)** | Calibração de fábrica de teclas, pads e wheels (`0xC1224`) |
| `0xC2000 – 0xE9FFF` | 160 KiB | `FL_BIG` (Stock `USRFLASH`) | Opcional (`plat_data_*`) | **Não usar** no Master Firmware (preserva retorno limpo ao stock) |
| `0xEA000 – 0xEAFFF` | 4 KiB | `FL_STOCKTAG` | Erase-only se usar `FL_BIG` | Não tocar enquanto `FL_BIG` não for usada |
| `0xF4000 – 0xFDFFF` | 40 KiB | `USR` (Recursos stock) | **NUNCA** | Protegida por `FL_PROTECTED` |
| `0xFF000 – 0xFFFFF` | 4 KiB | `key_mac` | **NUNCA** | Protegida por `FL_PROTECTED` |

> **Regra de ouro de segurança:** Jamais relaxar `FL_GUARD` / `FL_ERASE_GUARD` / `FL_PROTECTED` em `fm1_flash_map.h`, e manter `flash_test.py` + `smk_flash_test.c` como gate obrigatório em todo build.

### 2.2 Mapa de SRAM (512 KiB) e o Gargalo Oculto do `erik37`

Fonte verificada: `base/device/app.ld` e análise de seções `.pool` / `.bss`.

| Região Linker | Endereço | Tamanho | Uso Atual no `erik37` |
| --- | --- | ---: | --- |
| `RAMTEXT` | `0x01C00000` | 24 KiB | Driver de Flash em RAM + `.volatile_ram_code` + `.rf_trim` (BLE) |
| `RAM` (`.data`/`.bss`) | `0x01C08000` | 96 KiB | Variáveis globais, `vc[28]` (~6,2 KiB), `res_buf` (6 KiB), `fdn_buf+ap+pre` (20,7 KiB), runtime USB/HAL |
| `POOL` (`.pool`) | `0x01C20000` | **336 KiB** | `draw.c` (`W` 168,75 KiB + `BGI` 56,25 KiB + `MASK` 56,25 KiB + `BAND` 7,5 KiB = **~289 KiB**), `gfx.c` (`cv_px` 22,5 KiB), `boot.c` |
| Stacks + Guards | `0x01C74000` | 32 KiB | User stack (~23,75 KiB) + ISR stack (~7,75 KiB) + 2x guard bands 256 B |
| `NOINIT` | `0x01C7C000` | 15,3 KiB | Log de crash/rádio persistente entre resets |
| Reserved | `0x01C7FD50` | 688 B | `boot_info`, mailbox `usb_update_mode` (`0x01C7FD80`), tabela de vetores |

> **Descoberta crítica da auditoria:** No `erik37`, o compositor gráfico RGB888 de tela cheia (`app/draw.c`) consome **~289 KiB dos 336 KiB da `.pool`**, deixando menos de 25 KiB livres para áudio/samples em RAM.  
> **Decisão arquitetural obrigatória:** Na Master Stage Firmware, a UI será redesenhada com **renderização por faixas RGB565** (ex.: 1 buffer de faixa `240 × 24 × 2 = 11,25 KiB` + `APP_CANVAS_PX` reduzido), **liberando ~275–285 KiB reais na `.pool`** para o cache de bancos Block-ADPCM carregados do MicroSD e buffers de FX/arranjador.

### 2.3 Orçamento de CPU e Errata do AC791N (`pi32v2`)

- **Clock e latência:** Audio DMA em 44,1 kHz estéreo, `APP_BLOCK = 256` frames (5,8 ms por half-buffer), processado internamente em sub-blocos de `32` amostras (0,725 ms). A 320 MHz (clock SDK; 360 MHz no bootloader), temos **~7.256 ciclos/amostra** (~5.580 instruções/amostra com CPI ≈ 1,3).
- **Teto operacional:** Manter o pior caso **≤ 75% @ 320 MHz** (~4.185 instruções/amostra). Acima de 90%, o gancho `APP_OVERLOAD` dispara descarte progressivo de vozes (`voice_shed`) sem causar `xrun`.
- **Errata crítica (`base/bsp/docs/CPU.md`):** Multiplicações `32×32→64` inline próximas a loads de 16 bits (`h[...]`) podem corromper 1 bit de registrador no AC791N. **Regra obrigatória para todos os novos motores (Órgão, FM, VA, FX):** toda operação `int64_t` / `uint64_t` de multiplicação em laço quente deve residir em helpers `static __attribute__((noinline))` (ex.: `mulq30`, `mulq31`, `muls`), validados automaticamente pelo `mul64_check` do `build.py`.

### 2.4 Especificação de Hardware do Mod MicroSD (`m-bootloader`)

Fonte verificada: `m-bootloader/rust/src/sdboot.rs` e `base/bsp/boards/smk37/fm1_lcd_hw.h`.

No SMK-37, o barramento **SPI1 (`0x11D00`)** passa a ser compartilhado por **3 periféricos**:

| Periférico | Grupo SPI1 (`IOMAP_CON1 bit 4`) | Pinos | Chip Select / Controle |
| --- | --- | --- | --- |
| **Display LCD ST7789** | Grupo A (`0`) | `PB6` CLK, `PB7` MOSI, `PB5` D/C | `PC8` = **LOW** (ativo baixo) |
| **16 Pad LEDs RGB** | Grupo B (`1`) | `PC10` DO (WS2812 @ `BAUD=8`) | `PC8` = HIGH (LCD desabilitado) |
| **Cartão MicroSD (Mod)** | Grupo A (`0`) | `PB6` CLK, `PB7` MOSI, **`PB5` MISO** | **`CS_SD = NOT PC8`** (inversor: SD ativo quando `PC8` = **HIGH**) |

**Regras obrigatórias do árbitro SPI1 (`app/sd/sd_spi.c`):**
1. **Nunca acessar o MicroSD na ISR de áudio** (`app_render`) nem na ISR de 1 kHz (`app_tick`). Todo acesso ao cartão ocorre exclusivamente no **main loop** (`app_frame` / `app_loop`).
2. **Protocolo de sessão (`sd_session_open` / `sd_session_close`):**
   - Aguardar fim de DMA do LCD/LEDs (`fm1_lcd_wait()`).
   - Enviar NOP (`0x00`) ao LCD (`PB5=0, PC8=0, SPI1_CON=0x4021`) para que bytes subsequentes com `PC8=1` sejam ignorados pelo painel.
   - Reconfigurar `PB5` como entrada (MISO com pull-up) e `SPI1_CON = 0x4029` (DI/DO separados); iniciar em ~400 kHz (`CMD0/CMD8/ACMD41/CMD58`) e subir para ~15 MHz (`SPI1_BAUD = lsb_mhz / 4 - 1`) na transferência de dados.
   - Ao fechar (`sd_session_close`), deselecionar SD (`PC8=0` brevemente só após `0xFF`, ou manter `PB5` restaurado como saída alta, `SPI1_CON = 0x4021`, `SPI1_BAUD = fm1_lcd_cur_baud`) antes de liberar o barramento de volta para LCD e Pad LEDs.
3. **Resiliência sem cartão:** Não há pino de *card-detect* físico. O probe na inicialização (`sd_probe`) com timeout curto (~20 ms) ativa automaticamente o **modo Fallback em Flash** se nenhum cartão responder.

---

## 3. Arquitetura Modular da Master Stage Firmware

### 3.1 Diagrama de Camadas e Separação de Módulos

```mermaid
flowchart TD
    subgraph HAL["Camada Base (Intocada: base/)"]
        PLAT["fm1-base plat.h\nTeclas 37 / Pads RGB / 4 Faders / Wheels / Pedal"]
        MIDI["USB-MIDI + BLE-MIDI\n(plat_ble_enable on/off)"]
        STORE["Flash Store A/B\n(0x9D000..0xAFFFF)"]
        SPI1["SPI1 Bus Arbiter\n(LCD + RGB Pads + MicroSD)"]
    end

    subgraph STORAGE["Subsistema MicroSD (app/sd/)"]
        SDSPI["sd_spi.c\nDriver SPI1 + Protocolo SDHC"]
        FAT["sd_fat32.c\nLeitor FAT32 Read-Only (~3 KiB)"]
        LOADER["sd_loader.c\nCarga sob demanda (.msbank, .syx, .sty)"]
    end

    subgraph STAGE["Camada de Performance e UI (app/stage/ & app/seq/)"]
        PERF["stage_perf.c\nLayer / Split (até 2 timbres)\n+ Slot Acompanhamento (máx. 3 ativos)"]
        CTRL["stage_ctrl.c\n16 Pads (Setlist / Var / Drum / Seq)\n4 Faders Mixer + Modo Controlador MIDI"]
        SEQ["app/seq/\nArpejador + Sequenciador Leve\n+ Mini Arranjador (Acordes + Estilos SD)"]
        UI["stage_ui.c\nRenderizador por Faixas RGB565 (~12 KiB RAM)"]
    end

    subgraph DSP["Motor de Áudio Tempo Real -O2 (app/dsp/)"]
        MIX["stage_mix.c\nRoteador 3 Slots + Voice Shedding + Bus FX"]
        E1["eng_sampler.c\nMulti-Sampler Block-ADPCM + Bateria"]
        E2["eng_organ.c\nTonewheel 9 Drawbars + Click/Perc + Rotary"]
        E3["eng_fm.c\nFM 6-Op DX7 + Parser .syx"]
        E4["eng_va.c\nVirtual Analógico / Supersaw + SVF + Glide"]
        FX["fx_bus.c\nFDN Reverb / Chorus / Drive / EQ / Rotary"]
    end

    PLAT --> CTRL
    MIDI --> PERF
    SPI1 --> SDSPI --> FAT --> LOADER
    SPI1 --> UI
    STORE --> PERF
    CTRL --> PERF
    CTRL --> SEQ --> PERF
    LOADER --> E1
    LOADER --> E3
    LOADER --> SEQ
    PERF --> MIX
    MIX --> E1 & E2 & E3 & E4
    E1 & E2 & E3 & E4 --> FX
```

### 3.2 Estrutura de Pastas e Arquivos Proposta (`app/`)

Para não quebrar o build do `erik37` durante a transição, os novos módulos entram de forma incremental sob `app/`:

```text
app/
├── fm1.toml                      # Atualizado por fase: ble = true (opcional --no-ble), o2 = [motores]
├── app.h / app.c                 # Entrada principal e contrato fm1-base
├── dsp/
│   ├── engine_iface.h            # Interface comum (init, note_on/off, cc, bend, render_block, shed)
│   ├── dsp_math.h                # Helpers fixed-point noinline (mulq30, mulq31, muls, sinq, sat16)
│   ├── erk_codec.h               # Preservado da base (Block-ADPCM 4,25 bits/amostra)
│   ├── ms_bank.h                 # Generalização de erk_bank.h ("MSB1": 128 teclas, kits, choke, ADSR)
│   ├── eng_sampler.c             # Evolução modular de erk.c (Piano, Brass/Metais, Kits Samba/Bateria)
│   ├── eng_organ.c               # Órgão Tonewheel aditivo (9 drawbars, key click, percussion, drive)
│   ├── eng_fm.c                  # Síntese FM 6 operadores compatível com bancos DX7 (.syx 4104 B)
│   ├── eng_va.c                  # VA / Supersaw (2x osc ou 7-saw detuned, SVF ressonante, glide)
│   ├── fx_bus.c                  # Reverb FDN 8-linhas (22 kHz), Rotary/Leslie estéreo, Chorus/EQ
│   └── stage_mix.c               # Orquestrador de até 3 slots ativos + gerenciamento de union RAM
├── sd/
│   ├── sd_arbiter.h/.c           # Mutex/sessão SPI1 (LCD + Pad LEDs + MicroSD)
│   ├── sd_spi.h/.c               # Camada física SD/SDHC (target) + stub de pasta local (host)
│   ├── sd_fat32.h/.c             # Leitor FAT32 enxuto (diretórios `/BANKS`, `/DX7`, `/STYLES`)
│   └── sd_loader.h/.c            # Carregador assíncrono/em chunks para `.pool` + validação de CRC/magic
├── seq/
│   ├── chord_detect.h/.c         # Detecção leve de acordes na zona esquerda (Maj, Min, 7, m7, dim, sus)
│   ├── arranger.h/.c             # Mini arranjador enxuto (reproduz padrões SD: bateria + baixo + comp)
│   ├── arp.h/.c                  # Arpejador (BPM, Up/Down/UpDn/Rnd, oitavas, gate, swing, hold)
│   └── seq_lite.h/.c             # Sequenciador leve por passos/frases (4 pistas curtas / metrônomo)
├── stage/
│   ├── stage_perf.h/.c           # Modelo de Performance (Layer/Split, Setlists, 16 Pads, 4 Faders)
│   ├── stage_midi.h/.c           # Roteamento USB/BLE-MIDI + Modo Controlador MIDI (Local Off/On)
│   └── stage_ui.h/.c             # UI leve por faixas RGB565 (Play, Mixer, Engine Edit, SD Browser, BLE)
├── assets/
│   └── fallback_piano.bank       # Banco de emergência mínimo em Flash (~72 KiB, 9 zonas, 1 layer)
└── tests/
    ├── run_tests.sh              # Expandido com testes de cada motor, SD mock, arranjador e budget
    ├── engine_test.c             # Testes unitários dos 4 motores + stage_mix
    ├── sd_mock_test.c            # Testes FAT32 + carga sob demanda sem hardware
    └── target_budget.py          # Atualizado para medir todos os 4 motores + combinações Layer/Split
```

### 3.3 Detalhamento dos 4 Motores de Síntese

1. **Multi-Sampler Cromático & Bateria (`eng_sampler.c`):**
   - Reaproveita o decoder `erk_codec.h` (Block-ADPCM 4,25 bits/amostra) e interpolação cúbica/linear por faixa.
   - Generaliza `erk_bank.h` para `ms_bank.h` (`MSB1`): suporta modo **Cromático** (Piano com 2–3 layers de velocity + ressonância/damper opcional; Brass/Sax/Trompete/Trombone com attack expressivo e loop sustentado) e modo **Percussão/Kit** (ex.: Kit Samba com surdo, tamborim, pandeiro, agogô, caixa, prato + *choke groups* e one-shot sem loop).
   - **Fallback de Flash:** banco mínimo em XIP (~72 KiB: Piano elétrico/acústico reduzido de 9 zonas, 1 layer) garante operação imediata se o MicroSD estiver ausente.
2. **Órgão Tonewheel Aditivo (`eng_organ.c`):**
   - 91 tonewheels virtuais em fase contínua (ou tabela senoidal de 256 pontos com acumulador de fase por nota/wheel, evitando aliasing no agudo com *foldback* clássico).
   - **9 drawbars** mapeados nos 4 faders (bancos A/B via `SB_FADER_BANK`) + encoders `K1–K4`.
   - **Key click** (transiente curto de ruído filtrado no ataque), **Percussion** (2nd / 3rd harmônico, normal/soft, fast/slow, *single-trigger*), **Drive/Overdrive** (soft-clipper `tanh` polinomial) e **Rotary/Leslie** estéreo (dois rotores — horn + bass — com modulação de amplitude/Doppler e rampa de aceleração Slow ↔ Fast controlada pela **Mod Wheel**).
3. **Síntese FM 6 Operadores (`eng_fm.c`):**
   - 6 operadores senoidais em fixed-point Q15/Q24 com tabela seno/exp (estilo DX7), 32 algoritmos clássicos, feedback no operador dedicado, envelopes de 4 taxas/4 níveis (EG) e LFO de pitch/amplitude.
   - **Compatibilidade `.syx`:** parser nativo de dumps padrão DX7 de **4.104 bytes** (32 patches empacotados de 128 bytes cada) lidos diretamente do MicroSD (`/DX7/*.SYX`), permitindo carregar centenas de timbres clássicos (Rhodes/EPs, Leads, Pads, Synth Brass) com custo desprezível de RAM (~4,1 KiB para o banco inteiro de 32 vozes!).
4. **Virtual Analógico / Supersaw (`eng_va.c`):**
   - Osciladores *band-limited* (PolyBLEP ou wavetables mip-mapped por oitava: Saw, Pulse/PWM, Tri, Sub) + modo **Supersaw** (5 ou 7 dentes de serra com detune e spread estéreo).
   - Filtro ressonante **SVF (State Variable Filter)** 12/24 dB (LP/BP/HP) em fixed-point com saturação suave, 2 envelopes ADSR (Amp + Filter), LFO e **Glide/Portamento** (mono/legato ou poli).

---

## 4. Estratégia de Memória (Flash, RAM Compartilhada e SD Sob Demanda)

### 4.1 Orçamento de Flash XIP (Slot `0x97400` = ~605 KiB)

| Componente | Tamanho Estimado | Observação |
| --- | ---: | --- |
| `fm1-base` + `felucca-bsp` (USB, LCD, HAL) | ~75 KiB | Base existente |
| Pilha BLE-MIDI (`ble = true`, libs JieLi + shim) | ~65 KiB | Opcional em build `--no-ble` (reduz para 0 KiB) |
| 4 Motores DSP (`sampler`, `organ`, `fm`, `va`) + `fx_bus` | ~60 KiB | Código `-O2` + tabelas seno/exp/filtros |
| Subsistema SD (`sd_spi`, `sd_fat32`, `sd_loader`) | ~12 KiB | Driver + FAT32 read-only |
| Arranjador + Arpejador + Sequenciador + Performance/UI | ~45 KiB | Código `-Os` + fontes compactas |
| **Banco de Emergência na Flash (`fallback_piano.bank`)** | **~72 KiB** | Piano utilizável sem cartão SD |
| **Total Estimado** | **~329 KiB** | **~276 KiB de folga** dentro dos 605 KiB do slot SMK-37 |

### 4.2 Orçamento de RAM (`RAM` 96 KiB + `POOL` 336 KiB = 432 KiB úteis)

A chave para caber tudo com folga na SRAM interna sem PSRAM é:
1. **Substituir o framebuffer RGB888 de 289 KiB do `erik37` por renderização em faixas RGB565 (~12 KiB)**.
2. **Alocação compartilhada por `union` (`stage_slot_ram_u`)** para os estados de voz dos motores (um slot nunca executa dois motores ao mesmo tempo).
3. **Arena dinâmica de Sample RAM (`sd_sample_arena`) na `.pool`**, particionada conforme os slots ativos.

#### Distribuição da Seção `RAM` (`.data` + `.bss` — limite 96 KiB)

| Bloco | Tamanho | Observação |
| --- | ---: | --- |
| Plataforma `fm1-base` + USB + DMA áudio | ~24 KiB | Fixo |
| Pilha BLE-MIDI (quando compilada com `ble = true`) | ~28 KiB | Quando BLE desligado em runtime (`plat_ble_enable(0)`), economiza bateria/CPU; build `--no-ble` libera os 28 KiB |
| **Pool de Vozes Compartilhado (`union`) — 3 Slots** | **~14 KiB** | Ver estrutura `union` abaixo |
| Estado do Arranjador / Arpejador / Seq / Performance | ~8 KiB | Acordes, padrões ativos em RAM, setlists |
| Variáveis globais / folga de segurança | ~22 KiB | Margem para evitar overflow em `.bss` |
| **Total `RAM` (`.data` + `.bss`)** | **~96 KiB** | Dentro do limite (com ~28 KiB extras se `--no-ble`) |

#### Distribuição da Seção `POOL` (`.pool` — limite 336 KiB)

| Bloco na `.pool` | Tamanho | Observação |
| --- | ---: | --- |
| UI por faixas RGB565 (`BAND` 240×24) + `gfx.c` canvas | ~24 KiB | Redução de 289 KiB → 24 KiB (**+265 KiB recuperados**) |
| Buffers de FX compartilhados (`FDN Reverb` + `Resonance` / `Rotary`) | ~28 KiB | Movidos de `.bss` para `.pool`; Resonance e Rotary compartilham buffer em `union` |
| Cache de banco `.syx` (DX7) + Estilos/Padrões SD carregados | ~16 KiB | Até 2 bancos `.syx` (8 KiB) + estilo arranjador ativo (8 KiB) |
| Buffer de setor SD + scratch de carga | ~4 KiB | Alinhado a 4 bytes |
| **`sd_sample_arena` (Amostras Block-ADPCM carregadas do SD)** | **~256 KiB** | Particionamento dinâmico conforme a tabela abaixo |
| **Total `POOL`** | **~328 KiB** | Dentro dos 336 KiB (`0x54000`) com 8 KiB de reserva |

#### Estrutura de `union` para Vozes Compartilhadas e *Patch Remain*

```c
/* Cada slot de performance (A: Principal, B: Layer/Split, C: Acompanhamento)
 * instancia apenas o estado do motor selecionado naquele slot. */
typedef union {
    sampler_slot_t sampler;   /* até N vozes Block-ADPCM (stream + filtro + env) */
    organ_slot_t   organ;     /* estado de tonewheels + percussion + key click */
    fm_slot_t      fm;        /* até N vozes DX7 (6 ops x fase/env) */
    va_slot_t      va;        /* até N vozes VA/Supersaw (oscs + SVF + 2x ADSR) */
} engine_slot_state_u;

typedef union {
    res_state_t    piano_res; /* 12 combs de ressonância simpática (~6 KiB) */
    rotary_state_t leslie;    /* Linhas de delay Doppler + crossover (~6 KiB) */
} aux_fx_state_u;
```

- **Patch Remain na troca de timbres/setlist:** Ao trocar de preset pelos pads, as vozes ainda ativas ou sustentadas pelo pedal de sustain são marcadas como `dying/tail` e continuam concluindo seu *release* naturalmente (dentro do orçamento total de polifonia/vozes), enquanto apenas as novas notas já disparam no novo timbre. No caso de troca que exija recarregar um novo banco do MicroSD na mesma região da `sd_sample_arena`, aplica-se um *fade-out* limpo (~5 ms) apenas nas vozes vinculadas ao banco substituído, mantendo intactas as vozes de outros motores/partições.

#### Particionamento Dinâmico da `sd_sample_arena` (~256 KiB)

Como **Órgão**, **FM** e **VA** usam **0 bytes** da `sd_sample_arena`, toda a arena de 256 KiB fica disponível para os slots que usam o Multi-Sampler:

| Cenário de Palco | Slot A (Principal) | Slot B (Layer/Split) | Slot C (Acomp.) | Uso da `sd_sample_arena` |
| --- | --- | --- | --- | --- |
| **Solo Piano HQ** | Piano SD (~240 KiB, 18 zonas, 2–3 layers) | Desligado | Desligado | 240 KiB |
| **Piano + Órgão / FM / VA** | Piano SD (~240 KiB) | Órgão / FM / VA (0 KiB) | Desligado | 240 KiB |
| **Piano + Brass (Layer/Split)** | Piano SD Compacto (~144 KiB) | Brass / Sax / Metais (~104 KiB) | Desligado | 248 KiB |
| **Samba / Arranjador + Piano** | Piano SD Compacto (~144 KiB) | Desligado | Kit Samba (~64 KiB) + Baixo (~32 KiB) | 240 KiB |
| **Samba / Arranjador + Órgão/FM/VA** | Órgão / FM / VA (0 KiB) | Desligado | Kit Samba (~96 KiB) + Baixo/Comp (~64 KiB) | 160 KiB |

> **Carregamento sob demanda do SD:** Ao trocar de timbre ou setlist, o áudio aplica um *fade-out* rápido (~5 ms) apenas no slot sendo recarregado, o `sd_loader` lê o arquivo `.msbank` em blocos de 512 bytes via `sd_session_open/close` (chamando `plat_yield()` a cada 8 KiB para manter UI/USB/watchdog vivos) — a ~15 MHz SPI1, um banco de 144 KiB carrega em **~120–180 ms** — e então reativa o slot sem glitches nos outros slots.

---

## 5. Orçamento de CPU e Limites Dinâmicos de Polifonia

Para garantir zero `xruns` no palco (teto de **≤ 75% CPU @ 320 MHz**, com `APP_OVERLOAD` ativo > 90%):

### 5.1 Regras de Camadas Simultâneas
- **Performance de Teclado (Layer ou Split):** máximo de **2 timbres simultâneos** (Slot A + Slot B).
- **Com Acompanhamento (Mini Arranjador ou Sequenciador):** máximo de **3 sons ativos** (Slot A principal + Slot C1 Bateria/Percussão + Slot C2 Baixo/Acompanhamento; ativar o Arranjador pausa automaticamente o Slot B de Layer para preservar o orçamento de CPU e RAM).

### 5.2 Tabela de Polifonia Dinâmica (por Modo)

| Modo / Combinação Ativa | Slot A | Slot B | Slot C (Acomp.) | FX Ativos | CPU Est. @ 320 MHz |
| --- | --- | --- | --- | --- | ---: |
| **Single: Piano / Multi-Sampler** | 16–20 vozes | — | — | FDN Reverb + Res | ~55–68% |
| **Single: Órgão Tonewheel** | Polifonia total (tonewheel) | — | — | Drive + Rotary + Rev | ~38–48% |
| **Single: FM 6-Op (DX7)** | 12 vozes | — | — | Chorus + FDN Rev | ~52–64% |
| **Single: VA / Supersaw** | 8 vozes (Supersaw 5x) / 12 (2-osc) | — | — | Chorus + FDN Rev | ~50–65% |
| **Layer/Split: Sampler + Sampler** | 10 vozes | 6 vozes | — | FDN Reverb | ~60–70% |
| **Layer/Split: Sampler + FM/VA** | 10 vozes | 6 vozes (FM/VA) | — | FDN Reverb | ~58–70% |
| **Layer/Split: Sampler + Órgão** | 10 vozes | Tonewheel | — | Rotary + FDN Rev | ~58–68% |
| **Arranjador: Principal + Samba/Baixo** | 8 vozes (ou Órgão) | *(desligado)* | 6 vozes Drum + 2 Baixo | FDN Reverb | ~62–72% |

> **Proteção em tempo real (`stage_mix_shed`):** Se `plat_cpu_pct() > 90%`, o mixer descarta primeiro vozes em *release* do Slot B, depois do Slot C (mantendo kick/surdo), e por fim as notas mais antigas/fracas em *release* do Slot A.

---

## 6. Mini Arranjador Enxuto, Arpejador, Sequenciador e Palco

### 6.1 Mini Arranjador via MicroSD (`/STYLES/*.STY`)
- **Detecção básica de acordes (`chord_detect.c`):** analisa notas mantidas na zona esquerda do Split (ex.: `C3–B3` ou ponto de split configurável) com detecção de tríades e tétrades essenciais (**Maj, Min, 7, maj7, m7, dim, sus4** + inversão para nota de baixo) com janela de debounce de ~15 ms.
- **Formato de Estilo enxuto (`.STY`, ~4–8 KiB em RAM):** cabeçalho com BPM padrão, compasso (4/4, 2/4 samba, 3/4, 6/8) e **4 Variações (A, B, C, D)** + **Intro/Fill/Ending** opcionais. Cada variação armazena eventos compactos em ticks (96 PPQN):
  - **Pista 1 (Bateria/Percussão):** dispara notas no Kit Block-ADPCM (ex.: surdo, caixa, tamborim, pandeiro, prato).
  - **Pista 2 (Baixo/Acompanhamento):** gravada em intervalos relativos à tônica (C) e transposta em tempo real para a raiz/qualidade do acorde detectado.
- **Controle imediato nos Pads (Modo Arranjador & Acordes):**
  - **Linha superior (Pads 1–8):** seleção rápida da **qualidade do acorde** (`MAJ`, `MIN`, `7`, `M7`, `m7`, `SUS`, `DIM`, `LOCK`) combinada em tempo real com a tônica tocada nas teclas (ou detecção automática na zona esquerda quando nenhum pad de qualidade está travado).
  - **Linha inferior (Pads 9–16):** Variações `A–D`, `Fill`, `Intro/Ending`, `Sync Start` e `Start/Stop`.

### 6.2 Arpejador e Sequenciador Leve
- **Arpejador (`arp.c`):** rodando na ISR de 1 kHz (`APP_TICK`) ou sincronizado por amostras no bloco de 32 frames (jitter zero!), com **BPM (40–240)**, **Gate (10–100%)**, **Swing (50–75%)**, **Oitavas (1–3)**, **Direção (Up/Down/UpDn/Order/Rnd)** e **Hold**.
- **Sequenciador Leve (`seq_lite.c`):** gravador/reprodutor leve de frases/loops curtos (até 64 passos ou 4 compassos) usando o mesmo relógio do Arpejador/Metrônomo.

### 6.3 Mapeamento de Palco, Conectividade e BLE
- **16 Pads RGB (4 modos alternáveis via botões dedicados/menu + Brilho Global `25%–100%`):**
  1. **SETLIST / FAVORITOS (padrão de palco):** 16 patches/performances completas (Single, Layer ou Split + FX + Mix) com **esquema de cores RGB por categoria de timbre** (ex.: dourado = Piano, vermelho = Órgão, ciano = FM/EP, roxo = VA/Synth, verde = Brass/Metais, âmbar = Percussão/Kit) e controle global de brilho dos LEDs (`25%`, `50%`, `75%`, `100%`) salvo em Flash. Segurar 1 s salva o estado atual na Flash (`OBJ_SETLIST`).
  2. **ARRANJADOR / ACORDES & VARIAÇÕES:** linha superior seleciona qualidade do acorde (`MAJ`, `MIN`, `7`, `M7`, `m7`, `SUS`, `DIM`, `LOCK`) combinada com a tônica tocada; linha inferior controla Variações A–D, Fill, Intro/Ending e Start/Stop.
  3. **BATERIA / PERCUSSÃO:** disparo direto de 16 peças do kit (ex.: samba/percussão) com LED feedback.
  4. **SEQUENCIADOR:** edição/mute de passos e pistas.
- **4 Faders físicos (`plat_fader(0..3)`) com Pickup / Soft Takeover + Bancos de Faders:**
  - **Soft Takeover (Pickup):** ao alternar de preset ou de banco de faders (`SB_FADER_BANK`), o fader físico só assume o controle do parâmetro após cruzar o valor atual do preset/camada (com indicador visual de direção ↑/↓ na UI), eliminando saltos bruscos de volume, filtro ou *drawbars*.
  - **Banco 1 (Mixer de Palco):** Fader 1 = Volume Slot A, Fader 2 = Volume Slot B (ou Baixo), Fader 3 = Volume Bateria/Acompanhamento, Fader 4 = Nível de FX Master.
  - **Banco 2 (Efeitos / Macros):** Reverb Mix, Rotary Speed/Drive ou Cutoff/Resonance/Attack/Release (FM/VA).
  - **Banco 3 (Drawbars do Órgão):** controle em páginas dos 9 *drawbars* quando o motor Tonewheel estiver ativo.
- **Local Control & Knob Latch (Modo Controlador MIDI):**
  - **Local Control (Global ou por Preset):** permite desacoplar teclado e pads dos motores internos (`Local Off`) mantendo a transmissão completa via USB-MIDI, BLE-MIDI e TRS.
  - **Knob Latch:** alterna os 8 encoders (`K1–K8`) entre controle direto dos parâmetros do motor interno e envio de CCs MIDI externos configuráveis (com feedback visual no cabeçalho da tela).
- **Bluetooth MIDI (`fm1-base` `ble = true`):**
  - Usa a pilha aberta + shim já integrados em `base/ble/` e `base/device/radio.c`.
  - Controle de liga/desliga no menu Global (`plat_ble_enable(0/1)`) e opção salva em Flash (`APP_BLE_AT_BOOT`) para iniciar com o rádio desligado no palco, poupando bateria e evitando a janela de ~500 ms de calibração de RF no boot quando não necessário.

---

## 7. Plano de Implementação em Fases e Checklist de Verificação

Nenhuma alteração destrutiva será feita de uma só vez. Cada fase mantém o repositório compilável e testável.

### Fase 1 — Baseline, Ambiente de Build e UI Leve (Sem Alterar Áudio em Produção)
- **Objetivo:** Validar o build do `erik37` intacto, executar `app/tests/run_tests.sh` como linha de base, e criar o esqueleto modular (`engine_iface.h`, `dsp_math.h`) + protótipo da UI em faixas RGB565 para comprovar a liberação dos ~265 KiB na `.pool`.
- **Checklist de Verificação (Fase 1):**
  - [ ] `./build.sh` gera `erik37-smk37.fwsc` sem erros.
  - [ ] `app/tests/run_tests.sh` passa 100% (`engine`, `cpu-budget`, `flash`, `loader-range`, `smk-flash-map`, `simulator`, `screens`).
  - [ ] Relatório de mapa de memória (`nm` / `objdump -h`) confirma uso de `.bss` e `.pool` antes e depois da UI em faixas.
  - [ ] Zero alterações em regiões protegidas de `fm1_flash_map.h`.

### Fase 2 — Abstração de Bancos (`ms_bank.h`) e Subsistema MicroSD (`app/sd/`)
- **Objetivo:** Generalizar `erk_bank.h` para suportar bancos cromáticos + kits de bateria (`MSB1`), criar o banco mínimo de emergência na Flash (`~72 KiB`), implementar o árbitro SPI1 (`sd_arbiter.c`), o driver `sd_spi.c` (baseado no `m-bootloader`) e o leitor FAT32 (`sd_fat32.c`) com mock completo no host.
- **Checklist de Verificação (Fase 2):**
  - [ ] `sd_mock_test` no host carrega bancos `.msbank` (Piano, Brass, Kit Samba) de uma pasta local para a `sd_sample_arena` simulada.
  - [ ] Fallback automático para o banco mínimo em Flash quando não há cartão SD (testado no host e no hardware).
  - [ ] Teste no hardware SMK-37 (com mod MicroSD): leitura de arquivo de 200 KiB sem corromper o LCD nem os 16 Pad LEDs RGB e sem disparar watchdog.
  - [ ] `flash_test.py` confirma folga > 250 KiB no slot de app XIP.

### Fase 3 — Motores Órgão, FM (`.syx`), VA/Supersaw + Layer/Split + Ergonomia de Palco (`stage_mix.c`)
- **Objetivo:** Implementar e testar individualmente `eng_organ.c` (com Rotary na Mod Wheel), `eng_fm.c` (com loader `.syx`), `eng_va.c`, o mixer de 2 slots (`Layer` / `Split`) com `union` de RAM, **Patch Remain** na troca de presets, **Pickup / Soft Takeover** nos 4 faders (bancos Mixer / FX / Drawbars), **Local Control** (global/por preset) e **Knob Latch** para CCs externos.
- **Checklist de Verificação (Fase 3):**
  - [ ] Testes unitários em host (`engine_test.c`) renderizam WAV de referência para cada motor (Sampler, Órgão+Rotary, FM `.syx`, VA Supersaw) sem NaN, clipping severo ou vazamento de DC.
  - [ ] Teste de **Patch Remain**: troca de preset com pedal de sustain pressionado mantém o decay das vozes anteriores sem corte abrupto enquanto novas notas soam no novo timbre.
  - [ ] Teste de **Pickup / Soft Takeover**, **Local Control** e **Knob Latch** no simulador de host (zero saltos de valor ao trocar banco de faders; `Local Off` silencia motor interno mantendo saída MIDI).
  - [ ] `build.py` passa no `mul64_check` (zero multiplicações 64-bit inline em laços quentes).
  - [ ] `target_budget.py` confirma CPU **≤ 75% @ 320 MHz** em todas as combinações Single e Layer/Split da Seção 5.2.
  - [ ] Teste de estresse no simulador/hardware com acordes densos valida `APP_OVERLOAD` voice-shedding sem `xruns`.

### Fase 4 — Mini Arranjador (com Pads de Acordes), Arpejador, Sequenciador, Setlists e BLE-MIDI
- **Objetivo:** Integrar o 3º slot (acompanhamento), detecção de acordes + **Pads de Acordes** (`MAJ`, `MIN`, `7`, `M7`, `m7`, `SUS`, `DIM`, `LOCK`) + leitor de estilos `.STY` no SD, Arpejador (BPM/gate/swing/hold), Sequenciador leve, 16 Pads multi-modo (Setlists persistidos em `FL_DATA` com cores RGB por categoria e brilho global `25%–100%`) e toggle de BLE-MIDI.
- **Checklist de Verificação (Fase 4):**
  - [ ] Teste de detecção de acordes e **Pads de Acordes** (`MAJ`, `MIN`, `7`, `M7`, `m7`, `SUS`, `DIM`, `LOCK`) combinados à tônica tocada, sem notas presas (*stuck notes*).
  - [ ] Teste de troca de variações A–D nos pads sincronizada no compasso + carga de estilos de samba/pop/rock do SD.
  - [ ] Persistência de 16 Setlists, esquema de cores por categoria e brilho global (`25%–100%`) na Flash (`OBJ_SETLIST` dentro de `0x9D000..0xAEFFF`) sobrevive a power-cycle sem tocar `USRTRIM` (`0xC1000`).
  - [ ] Build com `ble = true`: alternar BLE On/Off em runtime funciona sem travar áudio; `target_budget.py` e `flash_test.py` passam no pacote final `.fwsc`.
