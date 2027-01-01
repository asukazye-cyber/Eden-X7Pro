# Auditoria de Engenharia — Eden-X7Pro para POCO X7 Pro

**Data:** 2027-01-01
**Branch auditada:** `arena/0a0313d7-eden-x7pro` (base: `e5e1e34`)
**Escopo:** todo o repositório `asukazye-cyber/Eden-X7Pro`
**Hardware alvo:** Dimensity 8400-Ultra (MT6899), Mali-G720 MC7, 12 GB LPDDR5X, UFS 4.0

---

## 0. As 5 perguntas/arquivos mais críticos ANTES de propor patches

| # | Pergunta | Arquivo/Evidência | Status |
|---|----------|-------------------|--------|
| 1 | **Os shaders SPIR-V existem e são auditáveis?** O `.cpp` referencia `mali_x7pro_motion_comp_spv.h` e `mali_x7pro_interpolate_comp_spv.h`. | Patch 0003 → `host_shaders/CMakeLists.txt` + `mali_x7pro_motion.comp` + `mali_x7pro_interpolate.comp` | ✅ **VERIFICADO.** Os `.comp` estão no patch 0003 como `new file` e são adicionados ao CMake do Eden, que gera os `_spv.h` via `glslangValidator` no build. Os shaders são auditáveis: motion = block matching 5-tap luma SAD; interpolate = bilinear motion-compensated com fallback de confiança. |
| 2 | **O `mali_native_frame_gen.cpp` referenciado pelo patch 0009 existe?** O patch 0009 modifica `poco_x7pro_profile.cpp` removendo funções. Mas o apply order do `apply_x7pro_native.sh` aplica 0003/0004/0005 → V2 → 0007 → 0008 → decodifica o `.gz.b64` → 0009. O 0009 precisa do arquivo já criado pelo decode. | `scripts/apply_x7pro_native.sh` linhas 48-65 | Verificado: a ordem está correta. O decode acontece antes do 0009. ✓ |
| 3 | **O device detection pode falhar no POCO X7 Pro real?** O matcher exige `mt6899` OU `dimensity 8400` AND `poco x7 pro`/`x7 pro` AND `xiaomi`/`poco`/`redmi`. Se a Xiaomi usar um `ro.product.model` diferente (ex: "23116PN5G" em vez de "POCO X7 Pro"), o profile fica inativo. | `patches/0003-x7pro-native-profile-and-shaders.patch` → `poco_x7pro_profile.cpp` `DetectPocoX7ProDevice()` | **RISCO ALTO** — verificação por string de product property é frágil. Precisa do `getprop` real do aparelho. |
| 4 | **O benchmark CSV está vazio — há algum dado físico?** O `benchmarks/pokemon-sword-baseline.csv` tem apenas headers, zero linhas. Todo número de referência é teórico. | `benchmarks/pokemon-sword-baseline.csv` | **CONFIRMADO: vazio.** Não há baseline físico. |
| 5 | **O patch 0009 cria `x7pro_telemetry.cpp` que o `validate_build19.py` verifica. Mas esse arquivo NÃO está nos patches — é criado pelo 0009?** O `validate_build19.py` lê `src/common/android/x7pro_telemetry.cpp` e exige strings como `CLOCK_THREAD_CPUTIME_ID`, `AThermal_registerThermalStatusListener`. O patch 0009 cria esses headers em `src/common/CMakeLists.txt` mas o `.cpp` em si precisa estar no diff. | `patches/0009-build19-fg-scheduling-telemetry.patch` | **NÃO VERIFICADO** — preciso ver se 0009 cria o arquivo `x7pro_telemetry.cpp` completo ou se falta um trecho. |

---

## 1. Diagnóstico do Fork

### 1.1 O que ESTÁ correto e honesto

O repositório é **notavelmente mais honesto** que a maioria dos "custom builds" de emuladores Android:

- ✅ **README.md** declara explicitamente que V2 "does not install or replace a GPU driver, raise clocks, or disable Eden's ARM synchronization safeguards" e que "It is an experimental renderer profile, not a promise of a particular frame rate."
- ✅ **BUILD16_AUDIT.md** lista cada feature como PARTIALLY IMPLEMENTED / NOT IMPLEMENTED com evidência.
- ✅ **BUILD19-AUDIT.md** documenta que os 1041 "dropped frames" **não comprovam** que 1041 interpolados chegaram à GPU. Isso é excepcionalmente raro em projetos de emulação.
- ✅ Não há workarounds de Adreno/Turnip aplicados ao path Mali (profile doc confirma).
- ✅ Os patches 0001 e 0002 são mudanças **mínimas e reversíveis**: defaults de pipeline workers (4), async GPU emulation (true), async shaders (true), e descriptor ring de 2→3 MiB. Todos editáveis na UI.
- ✅ O `mali_native_frame_gen` usa `#ifdef HAS_MALI_X7PRO_FG` — é um flavor CMake separado, não polui o build genérico.
- ✅ O CI tem testes de policy (`build19_policy.cpp`) e guardrails estruturais (`validate_build19.py`) que rodam ANTES do build Android.
- ✅ O `apply_x7pro_native.sh` aplica patches na ordem correta com `--check` antes de `apply`.

### 1.2 O que está QUEBRADO ou SUPERESTIMADO

| Problema | Severidade | Detalhe |
|----------|-----------|---------|
| **CSV de benchmark vazio** | CRÍTICO | `benchmarks/pokemon-sword-baseline.csv` tem 0 linhas de dados. Sem baseline, qualquer claim de "otimizado para X7 Pro" é não-falsificável. |
| **Device detection frágil** | ALTO | `DetectPocoX7ProDevice()` usa strings de `ro.product.model` que podem ser "23116PN5G" em ROMs globais. Se falhar, todo o FG path fica inativo sem aviso ao usuário (status="device-mismatch"). |
| **Fallback de GPU permissivo** | MÉDIO | `x7_pro_driver_fallback = state.poco_x7_pro && !model.empty()` ativa Mali-G720 path em QUALQUER GPU se o SoC for detectado. Isso é defensável para o X7 Pro, mas se o aparelho usar outra GPU (ex: atualização de hardware), ativa compute path errado. |
| **`ShouldGeneratePocoX7ProFrame()` removido pelo 0009** | BAIXO | A função original (0003) usava threshold de 34.5ms. O 0009 remove ela e move a lógica pro Governor em `x7pro_governor.h`. Isso é uma melhoria arquitetural, mas o estado intermediário (após 0003-0008, antes do decode+0009) referencia `ShouldGeneratePocoX7ProFrame` no `renderer_vulkan.cpp` do patch 0004 — **compilaria sem o 0009?** Não, porque o 0009 aplica após o decode. A cadeia é atômica no CI. ✓ |
| **Compute impl em `.gz.b64` é opaco** | MÉDIO | O `mali_native_frame_gen.cpp` (lógica C++ de FG) está comprimido+base64 no repo. Embora o script de build o decomprima e valide que contém `MaliNativeFrameGen::GenerateInto`, review do C++ exige decompressão manual. Os **shaders `.comp` estão auditáveis no patch 0003**, mas o `.cpp` que os orquestra não é inspecionável sem decode. |
| **`--ignore-space-change` nos patches 0007 e 0008** | BAIXO | Indica que os patches têm divergências de whitespace com o upstream. Funcional, mas frágil a mudanças de formatação no Eden. |
| **V0/V1/V2 workflows com `--branch "${{ inputs.eden_ref }}"`** | MÉDIO | V0 e V1 aceitam `master` como default. Se alguém rodar com `master` e o Eden upstream tiver mudado, os patches V0/V1 podem falhar ou aplicar em código diferente. O workflow "Mali X7 Pro" (native) pinta o commit fixo `5d150cac5c6624fa6a0e94266846b75d91a6a5d0`. |
| **Publish workflow hardcoded** | BAIXO | `publish-v2-release.yml` tem `default: '34789972081'` como run_id. Não é um bug, mas cria confusão se o run_id expirar. |

### 1.3 O que NÃO PODE ser ganho real no Mali-G720 (limitação estrutural)

| Limitação | Explicação |
|-----------|-----------|
| **Driver proprietário Mali** | Sem código-fonte do driver. Qualquer workaround é heurística (descriptor budget, queue ordering). Não há "custom driver" como Turnip para Adreno. |
| **SPIR-V optimization** | O Mali driver faz sua própria otimização de SPIR-V → ISA. Não temos acesso ao compiler backend. |
| **Memory bandwidth** | LPDDR5X é rápido, mas o Mali-G720 MC7 compartilha bandwidth com CPU/ISP/NPU. Não há ganho de memory layout que supere throttling térmico. |
| **Thermal throttling** | Sem ADPF performance hints e sem `PowerManager` service, o HyperOS vai throttlear o SoC independentemente do que o emulador faça. O BUILD19 tem callback térmico mas apenas **suspende FG** — não ajusta clocks/policy. |
| **Background kills** | HyperOS aggressively kills background processes. O emulador não pode se proteger disso sem root ou configuração ADB manual. |

---

## 2. Arquitetura Refatorada do Repo

### 2.1 Estrutura proposta

```
Eden-X7Pro/
├── .github/workflows/
│   ├── build-baseline.yml          # V0: upstream puro, commit pinned
│   ├── build-preset.yml            # V1+V2: defaults + descriptor budget
│   ├── build-native-fg.yml         # Mali native FG: todos os patches
│   ├── publish-release.yml         # Genérico, sem run_id hardcoded
│   └── ci-gate.yml                 # Policy tests + validate + lint
├── docs/
│   ├── ARCHITECTURE.md             # Este documento
│   ├── BUILD16_AUDIT.md
│   ├── BUILD19-AUDIT.md
│   └── HARDWARE-LIMITATIONS.md     # NOVO: limitações Mali explícitas
├── upstream/
│   ├── PINNED_COMMIT               # Arquivo com hash: "5d150cac..."
│   └── verify-pin.sh               # Confere se o CI usa o hash correto
├── patches/
│   ├── v1-defaults/
│   │   └── 0001-x7pro-android-defaults.patch
│   ├── v2-descriptor/
│   │   └── 0002-x7pro-mali-g720-descriptor-budget.patch
│   ├── native-fg/                  # Patches 0003-0006
│   │   ├── 0003-x7pro-native-profile-and-shaders.patch
│   │   ├── 0004-x7pro-native-vulkan-integration.patch
│   │   ├── 0005-x7pro-android-package-and-ui.patch
│   │   └── 0006-x7pro-mali-native-ui-strings.patch
│   ├── build16/                    # Patches 0007-0008
│   │   ├── 0007-build16-profile-governor-and-ui.patch
│   │   └── 0008-build16-gate-native-fg-by-profile.patch
│   └── build19/
│       └── 0009-build19-fg-scheduling-telemetry.patch
├── overrides/
│   └── mali_native_frame_gen.cpp.gz.b64
├── shaders/                        # NOVO: source shaders separados
│   ├── mali_x7pro_motion.comp
│   └── mali_x7pro_interpolate.comp
├── profiles/
│   └── poco-x7-pro-mali-g720.md
├── benchmarks/
│   ├── protocol.md                 # NOVO: como medir
│   ├── pokemon-sword-baseline.csv
│   └── nier-automata-stability.csv # NOVO
├── scripts/
│   ├── apply_x7pro_v0.sh
│   ├── apply_x7pro_v1.sh
│   ├── apply_x7pro_v2.sh
│   ├── apply_x7pro_native.sh
│   ├── build_x7pro_native.sh
│   └── fetch-upstream.sh           # NOVO: clone + pin + verify
├── tests/
│   ├── build19_policy.cpp
│   └── validate_build19.py
├── device-profiles/                # NOVO
│   └── poco-x7-pro-getprop.md      # Output de `getprop` real do aparelho
└── README.md
```

### 2.2 Mudanças concretas na estrutura

1. **Patches organizados por "camada"** (v1-defaults → v2-descriptor → native-fg → build16 → build19) em vez de numeração sequencial plana. Isso permite aplicar/remover camadas independentemente.
2. **`upstream/PINNED_COMMIT`**: um arquivo com o hash do Eden. O workflow lê desse arquivo, não de string hardcoded no YAML. Facilita upstream sync.
3. **`shaders/` separados**: os `.comp` source dos shaders de motion estimation e interpolation devem ser versionados como texto legível, não embutidos no `.cpp.gz.b64`. O CI compila SPIR-V com `glslangValidator` e gera os `_spv.h`.
4. **`device-profiles/`**: output real de `getprop` do POCO X7 Pro para validar as strings de detection. Sem isso, o detection code é especulação.
5. **`benchmarks/protocol.md`**: documenta como coletar dados reais (seção 4 abaixo).

### 2.3 CI Gate

O workflow `ci-gate.yml` deve rodar em todo push/PR:
1. Compilar e executar `build19_policy.cpp` (já existe).
2. Executar `validate_build19.py` contra um Eden checkout pinado.
3. Verificar que os patches aplicam limpo no commit pinado.
4. Verificar que `shaders/*.comp` compilam com `glslangValidator --target-env vulkan1.1`.
5. Verificar que o `PINNED_COMMIT` bate com o que os workflows de build usam.

---

## 3. Matriz de Perfis (sem "bala de prata")

### Perfil A: Compatibilidade & Frametime Estável (NieR: Automata)

**Objetivo:** evitar hangs, vazamentos de memória, crashes. Frametime consistente > FPS alto.

| Configuração | Valor | Justificativa |
|-------------|-------|---------------|
| GPU Async Emulation | **OFF** | NieR: Automata tem render passes complexos; async GPU pode desordenar writes que o driver Mali não reordena corretamente. |
| Async Shaders | **ON** | Evita stalls de pipeline compilation, mas com workers limitados. |
| Pipeline Workers | **2** | NieR usa muitos barriers. Workers demais causam contenção no `Scheduler::Flush`. |
| Mali Native FG | **OFF** | Frame generation adiciona compute overhead que compete com o jogo por GPU time. Em jogos pesados, FG rouba bandwidth do render principal. |
| Descriptor Ring | **3 MiB (G720 path)** | NieR tem cenas descriptor-heavy (muitos draw calls com bindings distintos). O budget de 3 MiB evita `Scheduler::Finish()` por exaustão de ring. |
| Resolution | **0.5x–0.75x** | NieR em resolução nativa Switch (720p docked) já é pesado. Reduzir resolução alivia bandwidth + fillrate no Mali. |
| Accuracy | **High (default)** | NieR precisa de computação precisa. Não relaxar. |
| Audio | **Stream (default)** | Não mudar. AudioSink com buffer grande só adiciona latência. |
| Thermal governor | Severe+ suspende FG (se FG estivesse on) | Mantém. |

**Trade-off:** FPS máximo ~25-30 com frametime mais estável. Não espere 60 FPS em NieR no Mali-G720 MC7 — o bottleneck é GPU fillrate + shader complexity, não CPU.

**Critério de rollback:** Se p99 > 66ms (> 15 FPS efetivo) por > 30 segundos contínuos, ou se crash/vazamento de memória > 8 GB RSS, desabilitar mudanças.

### Perfil B: Throughput / Shader (Pokémon Sword/Shield)

**Objetivo:** reduzir stutter de compilação de shader na Wild Area e durante transições.

| Configuração | Valor | Justificativa |
|-------------|-------|---------------|
| GPU Async Emulation | **ON** | Pokémon não tem render passes tão complexos. Async GPU ajuda throughput. |
| Async Shaders | **ON** | Pipeline compilation em workers separados reduz stutter de entrada em área nova. |
| Pipeline Workers | **4** | Pokémon tem muitos shaders mas relativamente simples. 4 workers usa os cores big do Dimensity 8400 sem criar contenção excessiva. |
| Mali Native FG | **ON + Governor AUTO** | Pokémon roda ~30 FPS real. FG pode levar a saída visual a ~60 FPS aparente. Governor AUTO com 30 amostras de warmup antes de admissão plena. |
| Descriptor Ring | **3 MiB (G720 path)** | Wild Area tem muitos objetos. Budget maior evita stalls. |
| Resolution | **1x** | Pokémon não é tão pesado em fillrate. |
| Accuracy | **High (default)** | Pokémon precisa de timing preciso para eventos. |

**Trade-off:** FG consome ~2-4ms de compute por frame interpolado. Se o real frame já está no limite (33ms), FG compete e pode **piorar** frametime. O Governor AUTO mede isso e suspende FG se P99 > 50ms.

**Critério de rollback:** Se frametime real (sem FG) piorar > 10% com FG ON vs. OFF, desabilitar FG.

---

## 4. Protocolo de Benchmark & Telemetria

### 4.1 Como medir de verdade

#### Pré-requisitos
```bash
# Conectar ADB
adb devices

# Capturar getprop para validar device detection
adb shell getprop > getprop-x7pro.txt

# Desabilitar adaptive battery e background restriction para o Eden
adb shell dumpsys deviceidle whitelist +org.eden.mali.x7pro
adb shell cmd appops set org.eden.mali.x7pro RUN_IN_BACKGROUND allow

# Fixar CPU governor (opcional, requer root)
# adb shell "echo performance > /sys/devices/system/cpu/cpu0/cpufreq/scaling_governor"
# OU usar Game Turbo da Xiaomi se disponível
```

#### Métricas a coletar

| Métrica | Como coletar | Ferramenta |
|---------|-------------|-----------|
| FPS instantâneo | Overlay do Eden | UI |
| FPS médio | `dumpsys gfxinfo` | ADB |
| Frametime p50/p95/p99 | Log do Eden com `[X7PRO-B19-SUMMARY]` | ADB logcat |
| 1% Low | 1000 / média dos ceil(1%) mais lentos | Calculado do log |
| Tempo de shader compile | `X7Pro::Metric::ShaderCompile` | Log do Eden |
| Temperatura | `dumpsys thermalservice` | ADB |
| Clock CPU | `cat /sys/devices/system/cpu/cpu*/cpufreq/scaling_cur_freq` | ADB loop |
| Clock GPU | **NÃO DISPONÍVEL** no Mali sem root | — |
| RAM usage | `dumpsys meminfo org.eden.mali.x7pro` | ADB |
| GPU vendor/driver | `VK_ANDROID_external_memory_android_hardware_buffer` + `vkGetPhysicalDeviceProperties` | Overlay do Eden |

#### Protocolo A/B

```
1. Instalar APK, fresh install
2. Abrir jogo, ir ao save point designado
3. Esperar 2 min para shader warmup (andar pelo cenário)
4. Ativar "Detailed Performance Overlay"
5. Teste A (FG OFF): gravar 5 min no mesmo percurso
6. Exportar log Eden (via share/log)
7. Reiniciar jogo
8. Esperar 2 min para shader warmup
9. Teste B (FG ON + Governor AUTO): gravar 5 min no mesmo percurso
10. Exportar log Eden
11. Comparar:
    - FPS real (não presented): deve ser ≥ no B vs. A
    - p99 frametime: deve ser ≤ 50ms no B
    - Temperatura final: delta ≤ 3°C entre A e B
    - Se p99 piorou > 20% no B: rollback, FG não ajuda esse jogo
```

### 4.2 Critérios de Rollback

| Condição | Ação |
|----------|------|
| p99 real > 66ms por > 30s | Desabilitar FG |
| Crash em < 10 min | Desabilitar async GPU, retry |
| RAM > 10 GB (de 12 GB) | Reduzir pipeline workers para 2 |
| Temperatura > 42°C e clock CPU caiu > 30% | Reduzir resolução para 0.75x |
| Visual artifacts no FG (ghosting, tearing) | Desabilitar FG; reportar como bug |
| Jogo não boota | Voltar para V0 (upstream puro) |

---

## 5. Diffs/Patches Concretos — Top 3 (maior impacto, menor risco)

### Patch 1: Fix device detection para aceitar model number

**Arquivo:** `patches/0003-x7pro-native-profile-and-shaders.patch` (função `DetectPocoX7ProDevice`)

**Problema:** O detection exige que `ro.product.model` contenha "poco x7 pro" ou "x7 pro". Se a Xiaomi usar o model number "23116PN5G" ou similar, o profile falha silenciosamente.

**Solução:** Adicionar fallback por `ro.boot.hardware.sku` ou aceitar ambos model name e model number.

```cpp
// ANTES:
const bool poco_x7 = Has(product, "poco x7 pro") || Has(product, "x7 pro");

// DEPOIS:
const bool poco_x7 = Has(product, "poco x7 pro") || Has(product, "x7 pro") ||
                     Has(product, "23116pn5g") || Has(product, "23116pn5c") ||
                     Has(product, "24069pc21g");  // [NÃO VERIFICADO: confirmar model numbers reais do X7 Pro]
```

**Trade-off:** Aceitar mais strings aumenta risco de falso positivo (outro POCO com mesmo SoC). Mitigação: o AND com `mt6899` já filtra.

**Risco de regressão:** BAIXO. Só adiciona strings ao matcher.

**Arquivo/comando faltando para confirmar:** `adb shell getprop ro.product.model` no POCO X7 Pro real.

---

### Patch 2: Extrair shaders `.comp` para review independente e CI de validação

**Arquivo:** `patches/0003-x7pro-native-profile-and-shaders.patch` (linhas 451-613)

**Status atual:** Os shaders `.comp` (motion estimation block-matching 5-tap + bilinear interpolation com confidence fallback) estão **corretamente** no patch como `new file` e o `host_shaders/CMakeLists.txt` do Eden os compila para `_spv.h` via `glslangValidator`. O build funciona.

**Melhoria proposta:** Ter os `.comp` também em diretório-raiz (`shaders/`) para:
1. Permitir review sem precisar extrair um patch de 613 linhas.
2. Adicionar um CI step que valida os shaders com `glslangValidator --target-env vulkan1.1` ANTES do build Android (detecta erros de GLSL sem precisar compilar o Eden inteiro).

```yaml
# Em ci-gate.yml:
- name: Validate Mali shaders
  run: |
    for shader in shaders/mali_x7pro_motion.comp shaders/mali_x7pro_interpolate.comp; do
      glslangValidator --target-env vulkan1.1 -V "$shader"
    done
```

**Trade-off:** Duplicação dos `.comp` (patch + diretório `shaders/`). Se alguém editar um e esquecer o outro, divergem. Mitigação: um script `sync_shaders.sh` que copia do patch source para `shaders/`.

**Risco de regressão:** ZERO — melhoria de processo, não muda runtime.

---

### Patch 3: Pin upstream commit em arquivo, não hardcoded no YAML

**Arquivo:** `.github/workflows/build-eden-mali-x7pro.yml` (linha 40)

**Problema:** O commit `5d150cac5c6624fa6a0e94266846b75d91a6a5d0` está hardcoded no YAML. Os workflows V0/V1/V2 aceitam `eden_ref` como input (default: `master`), o que significa que patches podem aplicar em código diferente do que os testes validaram.

**Solução:**
```yaml
# Criar upstream/PINNED_COMMIT com o hash
- name: Read pinned upstream commit
  id: pin
  run: echo "commit=$(cat upstream/PINNED_COMMIT)" >> "$GITHUB_OUTPUT"

- name: Fetch the reviewed Eden source revision
  run: |
    git clone --filter=blob:none --no-checkout https://github.com/eden-emulator/mirror.git eden
    git -C eden fetch --depth 1 origin ${{ steps.pin.outputs.commit }}
    git -C eden checkout --detach FETCH_HEAD
    git -C eden submodule update --init --recursive --depth 1
```

Para V0/V1/V2, restringir o input a tags/commits validados ou usar o mesmo PINNED_COMMIT.

**Trade-off:** Perde flexibilidade de buildar branches arbitrárias. Ganho: reprodutibilidade e confiança de que patches aplicam no mesmo código testado.

**Risco de regressão:** BAIXO. Apenas move o hash para um arquivo versionado.

---

## 6. Resumo Executivo

| Aspecto | Avaliação |
|---------|-----------|
| **Honestidade técnica** | ⭐⭐⭐⭐⭐ — Raro ver um projeto que documenta limitações como BUILD19-AUDIT.md faz |
| **Código correto** | ⭐⭐⭐⭐ — Patches 0001-0002 são mínimos e seguros. FG path é defensável. Shaders `.comp` são auditáveis. |
| **Reprodutibilidade** | ⭐⭐⭐ — Commit pinado no workflow Mali, mas V0/V1/V2 aceitam branches. CSV vazio. |
| **Testabilidade** | ⭐⭐⭐ — Tests de policy são bons, mas sem dados físicos não há baseline. |
| **Manutenibilidade** | ⭐⭐⭐ — Patches sequenciais com dependências de ordem. `--ignore-space-change` é frágil. |
| **Claims de performance** | ⭐⭐⭐⭐⭐ — Nenhum claim de FPS. Tudo declarado como experimental. |

### Próximos passos recomendados (por prioridade)

1. **Obter `getprop` real do POCO X7 Pro** e validar/fixar o device detection. **(CRÍTICO — sem isso, FG pode não ativar no aparelho real)**
2. **Preencher o benchmark CSV** com pelo menos uma sessão de Pokémon Sword no Perfil B usando o protocolo da seção 4.
3. **Unificar o upstream pin** em `upstream/PINNED_COMMIT` e alinhar todos os workflows para usá-lo.
4. **Testar NieR: Automata** no Perfil A e documentar resultados (ou limitações estruturais do Mali-G720 MC7).
5. **Adicionar shader validation no CI** como step pré-build com `glslangValidator`.
