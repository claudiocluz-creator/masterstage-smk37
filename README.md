# Master Stage — Firmware para M-Vave SMK-37 Pro

**Master Stage** é uma firmware completa de teclado de palco (*stage keyboard*) para o **M-Vave SMK-37 Pro** (compatível também com SMK-37 Elite, MKE-P37 e FM-1), construída sobre a base [Erik37](https://github.com/genkigenki/erik37), [fm1-base](https://github.com/charlesvestal/fm1-base) e [felucca-bsp](https://github.com/hugelton/felucca-bsp).

Funciona **100% na Flash interna** (sem necessidade de cartão MicroSD), com **Bluetooth MIDI (BLE)**, **USB-MIDI**, **áudio USB**, **Editor Web MIDI completo** e **21 testes automatizados**.

---

## Principais Recursos

### 5 Motores de Síntese Simultâneos (`Single`, `Layer`, `Split`, `Accomp`)
1. **Piano Acústico (PCM):** 4 presets internos — `#01 Concert`, `#02 Bright`, `#03 M1 Piano` e `#04 Felt` — com suporte a *Pad Layer* e banco interno na Flash (`fallback_stage.bank` + `m1_piano.bank`).
2. **Órgão Tonewheel (Hammond B3):**
   - 9 drawbars (`16'` a `1'`), EQ equilibrado nos agudos, *Percussion* 2nd/3rd (*single-trigger*), *Key Click* de ataque;
   - **Rotary / Leslie 122 estéreo** com velocidades `OFF / SLOW / FAST` e **controle progressivo contínuo via Mod Wheel**;
   - Pré-amplificador com saturação suave (*Drive* / *Preamp Glue*) e modelagem de gabinete (`PREAMP+CAB`).
3. **Síntese FM 6 Operadores (compatível com DX7):**
   - 32 algoritmos, 6 operadores com envelopes individuais, feedback, controle de Attack/Release/Oitava e **importação de arquivos `.syx` DX7** (bancos de 32 vozes ou vozes avulsas) pelo Editor Web MIDI.
4. **Sintetizador Virtual Analógico (VA / Supersaw / microKORG-inspired):**
   - **3 osciladores** (OSC 1 com Saw, Pulse/PWM, Triangle, Supersaw 5x, DWGS Digital + OSC 2 + OSC 3 + Sub-Osc -1 oitava + Cross-Mod);
   - Filtros selecionáveis (**SVF 12 dB/oct** e **Ladder 24 dB/oct**), ADSR de amplitude e filtro, LFO com *Poly-Mod*, *Stereo Voice Spread*, *Glide/Portamento* e modos **Poly / Mono / Legato**.
5. **Rhodes / Wurli EP (Modelagem Física):** piano elétrico expressivo sem uso de memória PCM (*Tine*, *Bark*, *Tremolo* e *Rate*).

### Cadeia de Efeitos, EQ & Performance ao Vivo
- **4 Efeitos simultâneos editáveis por patch:** Chorus Estéreo, Delay Estéreo (Normal ou Ping-Pong), Reverb e Insert selecionável (`Tremolo`, `Auto-Pan` ou `Phaser 4 estágios`);
- **EQ de 4 Bandas** (*Low Shelf*, *Low-Mid*, *High-Mid*, *High Shelf*) + **Compressor / Soft-Limiter** estéreo na saída master;
- **FM Drum Kit de 16 peças** totalmente editável (Pitch, Sweep, Decay, Timbre/Noise, Volume, Pan) salvo na Flash interna;
- **16 User Patches** + **16 Setlists RGB** salvos na Flash (`FL_DATA`);
- **Overdub Looper MIDI** (`SEQ REC/PLAY` com quantização e Undo), **Arranjador** e **Arpejador**.

---

## Editor Web MIDI (Chrome / Edge)

Abra [tools/smk37_editor.html](tools/smk37_editor.html) localmente no Chrome/Edge (ou acesse pelo **GitHub Pages** após habilitar a pasta `/docs`) para:
- Editar todos os motores (9 drawbars, 6 operadores FM, 3 osciladores VA, efeitos, EQ 4 bandas e FM Drum Kit) ao vivo via SysEx `F0 7D 37`;
- Importar bancos `.syx` do Yamaha DX7;
- Gerenciar, salvar e fazer backup JSON dos **16 User Patches** e **16 Setlists RGB**;
- Consultar o **Guia Completo** de operação do SMK-37 Pro integrado na última aba.

> **Nota de hardware:** no SMK-37 Pro, o knob `K5` é dedicado exclusivamente ao **Volume Geral (Master Volume)**.

---

## Instalação no SMK-37 Pro

1. Baixe `masterstage-smk37.fwsc` na seção **Releases** deste repositório (verifique o hash em `SHA256SUMS`).
2. Coloque o SMK-37 Pro em modo de atualização (segure `OCTAVE-` + `OCTAVE+` por 5 s) ou use o **M-Flasher** / instalador WebUSB via Chrome/Edge conectado por USB.
3. Você pode retornar à firmware original de fábrica a qualquer momento usando o atualizador oficial da M-Vave.

---

## Compilação e Testes (Linux / WSL 2)

Requer a toolchain JieLi (`base/tools/get_toolchain.sh`), o AC79 SDK e Python 3 (`Pillow`, `NumPy`):

```sh
export JIELI_TOOLCHAIN=/root/.jieli/toolchain
export AC79_SDK=/root/fw-AC79_AIoT_SDK

./build.sh                  # gera build/masterstage/*.fwsc, SHA256SUMS e simuladores host
sh ./app/tests/run_tests.sh # executa os 21 testes (DSP, CPU budget, Flash, no-sd-hw, telas)
```

---

## Créditos e Licença

Licenciado sob **GPL-3.0-or-later** com **Exceção de Linkagem para o SDK Bluetooth da JieLi AC79** (consulte [`LICENSE`](LICENSE), [`LICENSES/JieLi-SDK-linking-exception.txt`](LICENSES/JieLi-SDK-linking-exception.txt) e [`LICENSING.md`](LICENSING.md)).

Construído sobre a base **MPL-2.0** de [Erik37](https://github.com/genkigenki/erik37), [fm1-base](https://github.com/charlesvestal/fm1-base) e [felucca-bsp](https://github.com/hugelton/felucca-bsp).
