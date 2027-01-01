# Eden-Mali Adaptive Engine (EMAE) — Especificação de Arquitetura

**Versão:** 1.0
**Data:** 2027-01-01
**Hardware alvo:** POCO X7 Pro (2412DPC0AG) — Dimensity 8400-Ultra, Mali-G720 MC7, 12 GB LPDDR5X
**OS:** HyperOS 3.0.304.0.WOJMIXM.C07 | Android 16 | Kernel 6.6.118-android15-8
**Estado do repositório:** Branch `arena/0a0313d7-eden-x7pro` — PR #3 aberto
**Restrição crítica:** Patch 0003 **NÃO DEVE** ser editado manualmente (quebra offsets de 0007/0009).

---

## 1. Visão Geral do EMAE

O **Eden-Mali Adaptive Engine** é um framework de controle adaptativo em 5 camadas que estende o BUILD19 governor existente, adicionando:

1. **Bring-up auditável** — validação de hardware sem modificar patches existentes
2. **Governor térmico-causal com rollback** — métricas de temperatura → decisão → ação → reversão automática
3. **CI gate de shaders/patches** — validação sem quebrar offsets da cadeia 0003→0007→0009
4. **Perfis Throughput vs. Frametime Lock** — dois modos operacionais com transição dinâmica
5. **Benchmark CSV falsificável** — dados físicos coletados via ADB, não estimativas

### Princípios de Design

- **Não conflitar com 0003→0007→0009**: novos módulos vivem em arquivos separados ou são aplicados como patches independentes (0010+)
- **Observabilidade primeiro**: toda decisão do EMAE emite log estruturado `[EMAE-*]`
- **Rollback automático**: se métricas degradam > 15% por 30s, reverte para perfil anterior
- **Sem claims de FPS**: apenas métricas mensuráveis (p1/p99, temperatura, transições de fase)

---

## 2. Arquitetura em 5 Camadas

### Camada 1: Bring-up Auditável (Hardware Validation Layer)

**Objetivo:** validar que o hardware foi detectado corretamente sem modificar código existente.

**Arquivo:** `scripts/emae_bringup_check.sh` (novo, fora da cadeia de patches)

**Contrato:**
```bash
#!/usr/bin/env bash
# Valida device detection sem modificar patches
# Saída: JSON com status de cada componente

adb shell getprop | grep -E "ro.product.model|ro.board.platform|ro.soc.model" > /tmp/getprop.json
# Verifica se 2412DPC0AG está presente
# Verifica se Mali-G720 aparece em dumpsys gpu
# Emite: {"device_detected": true, "gpu_detected": true, "profile_active": true}
```

**Integração:** script standalone, não entra na cadeia de patches. Executado manualmente ou via CI pré-build.

**Critério de aceite:**
- ✅ `device_detected: true` (2412DPC0AG ou 2412dpc0a presente em getprop)
- ✅ `gpu_detected: true` (Mali-G720 em dumpsys gpu ou logcat `[MALI-FG] GPU detected`)
- ✅ `profile_active: true` (logcat mostra `result=waiting-for-mali-g720` ou `result=active`)

**Rollback:** se `device_detected: false`, diagnosticar com `getprop_x7pro.txt` e ajustar matcher em patch 0010 (não editar 0003/0007).

---

### Camada 2: Governor Térmico-Causal com Rollback

**Objetivo:** estender o BUILD19 governor com métricas térmicas causais e rollback automático.

**Arquivo:** `patches/0010-emae-thermal-causal-governor.patch` (novo patch, aplicado após 0009)

**Módulos:**

#### 2A. Thermal Sampler (`src/common/android/emae_thermal.h`)

```cpp
namespace EMAE::Thermal {
    struct Sample {
        int status;  // AThermalStatus: 0=light, 1=moderate, 2=severe, 3=critical
        float cpu_clock_mhz;
        float gpu_clock_mhz;  // [REQUER VERIFICAÇÃO: Mali expõe isso?]
        int64_t timestamp_ns;
    };
    
    class Sampler {
    public:
        void Start();  // registra callback AThermal_registerThermalStatusListener
        void Stop();
        Sample Current() const;
        bool IsThrottling() const;  // status >= moderate E cpu_clock caiu > 20%
    };
}
```

**Contrato:** callback térmico já existe no BUILD19 (`x7pro_telemetry.cpp`). EMAE apenas expõe métricas adicionais (cpu_clock, gpu_clock se disponível).

**Integração:** patch 0010 adiciona `emae_thermal.h/cpp` ao CMakeLists.txt (após 0009). Não modifica arquivos existentes do BUILD19, apenas adiciona novos.

#### 2B. Causal Governor (`src/common/android/emae_governor.h`)

```cpp
namespace EMAE {
    enum class Profile { Throughput, FrametimeLock };
    enum class Action { None, ReduceResolution, SuspendFG, DownshiftProfile };
    
    struct Decision {
        bool admit_fg;
        Action action;
        Profile target_profile;
        float confidence;  // 0.0-1.0, baseado em métricas térmicas
    };
    
    class CausalGovernor {
    public:
        Decision Decide(const Thermal::Sample& thermal, const X7Pro::Evidence& perf);
        void RollbackIfDegraded();  // se p99 piorou > 15% por 30s, reverte ação anterior
    private:
        Profile current_profile_{Profile::Throughput};
        Action last_action_{Action::None};
        std::chrono::steady_clock::time_point last_degradation_start_{};
    };
}
```

**Contrato:** estende `X7Pro::Governor` do BUILD19. Não substitui, apenas adiciona lógica térmica-causal.

**Integração:** patch 0010 cria `emae_governor.h/cpp` e modifica `renderer_vulkan.cpp` para chamar `CausalGovernor::Decide()` antes de `X7Pro::Admit()`.

**Critério de aceite:**
- ✅ Log mostra `[EMAE-GOV] thermal=moderate cpu_clock_drop=25% action=ReduceResolution`
- ✅ Se p99 piora > 15% por 30s após ação, log mostra `[EMAE-GOV] rollback action=ReduceResolution reason=p99_degradation`
- ✅ Temperatura volta ao normal → governor retoma ação original

**Rollback:** automático. Se ação não melhora métricas em 30s, reverte.

---

### Camada 3: CI Gate de Shaders/Patches sem Quebrar Offsets

**Objetivo:** validar que patches aplicam limpo e shaders compilam sem quebrar offsets da cadeia 0003→0007→0009.

**Arquivo:** `.github/workflows/emae-ci-gate.yml` (novo workflow)

**Steps:**
1. **Patch offset validation**: aplica 0003→0007→0009→0010 em sequência com `git apply --check`
2. **Shader compilation**: compila `.comp` files com `glslangValidator --target-env vulkan1.1`
3. **Device detection dry-run**: simula `DetectPocoX7ProDevice()` com getprop mockado
4. **Governor state machine test**: executa `build19_policy.cpp` (já existe) + novos testes EMAE

**Contrato:**
```yaml
name: EMAE CI Gate
on: [push, pull_request]
jobs:
  validate:
    steps:
      - name: Validate patch chain offsets
        run: |
          git clone --depth 1 https://github.com/eden-emulator/mirror.git eden
          git -C eden fetch --depth 1 origin $(cat upstream/PINNED_COMMIT)
          git -C eden checkout FETCH_HEAD
          for patch in patches/0003*.patch patches/0007*.patch patches/0009*.patch patches/0010*.patch; do
            git -C eden apply --check "$patch" || exit 1
          done
      
      - name: Validate shaders compile
        run: |
          for shader in shaders/*.comp; do
            glslangValidator --target-env vulkan1.1 -V "$shader" || exit 1
          done
```

**Integração:** workflow standalone, não entra na cadeia de patches. Executado em todo push/PR.

**Critério de aceite:**
- ✅ Todos os patches aplicam com `--check` sem erro
- ✅ Todos os `.comp` files compilam sem erro
- ✅ Testes de policy passam

**Rollback:** se patch novo quebra offset, reescrever como patch 0011+ ou ajustar hunk headers.

---

### Camada 4: Perfis Throughput vs. Frametime Lock

**Objetivo:** dois modos operacionais com transição dinâmica baseada em métricas.

**Arquivo:** `patches/0011-emae-profile-switcher.patch` (novo patch, aplicado após 0010)

**Perfis:**

#### Profile A: Throughput (padrão para jogos leves como Pokémon)

- **Objetivo:** maximizar FPS real (target 30-40 FPS)
- **Configuração:**
  - GPU async emulation: ON
  - Pipeline workers: 4
  - Mali FG: ON (governor AUTO)
  - Resolution: 1x
- **Transição para FrametimeLock:** se p99 > 40ms por > 10s

#### Profile B: Frametime Lock (para jogos pesados como NieR: Automata)

- **Objetivo:** manter p99 < 33ms, mesmo que FPS médio caia
- **Configuração:**
  - GPU async emulation: OFF
  - Pipeline workers: 2
  - Mali FG: OFF (ou governor CONSTRAINED)
  - Resolution: 0.75x
- **Transição para Throughput:** se p99 < 28ms por > 30s

**Módulo:** `src/common/android/emae_profile_switcher.h`

```cpp
namespace EMAE {
    class ProfileSwitcher {
    public:
        void Update(const X7Pro::Evidence& perf);
        Profile Current() const;
    private:
        Profile current_{Profile::Throughput};
        std::chrono::steady_clock::time_point degradation_start_{};
        std::chrono::steady_clock::time_point recovery_start_{};
    };
}
```

**Contrato:** chamado a cada frame no `Composite()` do `renderer_vulkan.cpp`. Se métricas degradam, transiciona para FrametimeLock. Se recuperam, transiciona para Throughput.

**Integração:** patch 0011 cria `emae_profile_switcher.h/cpp` e modifica `renderer_vulkan.cpp` para chamar `ProfileSwitcher::Update()`.

**Critério de aceite:**
- ✅ Log mostra `[EMAE-PROFILE] switch Throughput -> FrametimeLock reason=p99_degradation p99=42ms`
- ✅ Log mostra `[EMAE-PROFILE] switch FrametimeLock -> Throughput reason=recovery p99=26ms`
- ✅ Transições não ocorrem mais de 2x por minuto (histerese)

**Rollback:** se transições são instáveis (oscilação), aumentar histerese ou desabilitar switcher automático.

---

### Camada 5: Benchmark CSV Falsificável

**Objetivo:** coletar dados físicos via ADB, não estimativas.

**Arquivo:** `scripts/emae_benchmark_collect.sh` (novo script)

**Contrato:**
```bash
#!/usr/bin/env bash
# Coleta métricas durante sessão de jogo
# Saída: CSV com p1/p99/p95, temperatura, transições de perfil, ações do governor

SESSION_ID=$(date +%s)
adb logcat -c
adb logcat | grep -E "X7PRO-B19|EMAE" > /tmp/emae_log_$SESSION_ID.txt

# Parse log para CSV
python3 scripts/emae_parse_log.py /tmp/emae_log_$SESSION_ID.txt > benchmarks/emae_session_$SESSION_ID.csv

# CSV schema:
# timestamp,profile,p1_ms,p50_ms,p95_ms,p99_ms,temperature_c,cpu_clock_mhz,fg_phase,governor_action,rollback_triggered
```

**Integração:** script standalone, não entra na cadeia de patches. Executado manualmente durante benchmark.

**Critério de aceite:**
- ✅ CSV contém ≥ 300 amostras (5 min a 60 FPS)
- ✅ p99 < 33ms em Profile FrametimeLock
- ✅ Temperatura final ≤ temperatura inicial + 5°C
- ✅ Zero rollbacks em jogos leves (Pokémon em Profile Throughput)

**Rollback:** se CSV mostra degradação, ajustar perfil ou desabilitar EMAE para aquele jogo.

---

## 3. Plano de Arquivos e Contratos de Interface

### Estrutura de Diretórios

```
Eden-X7Pro/
├── patches/
│   ├── 0003-x7pro-native-profile-and-shaders.patch  (EXISTENTE, NÃO EDITAR)
│   ├── 0007-build16-profile-governor-and-ui.patch   (EXISTENTE, NÃO EDITAR)
│   ├── 0009-build19-fg-scheduling-telemetry.patch   (EXISTENTE, NÃO EDITAR)
│   ├── 0010-emae-thermal-causal-governor.patch      (NOVO)
│   └── 0011-emae-profile-switcher.patch             (NOVO)
├── src/ (após aplicação dos patches, no checkout do Eden)
│   └── common/android/
│       ├── poco_x7pro_profile.cpp                   (EXISTENTE, via 0003+0007)
│       ├── x7pro_telemetry.cpp                      (EXISTENTE, via 0009)
│       ├── emae_thermal.h                           (NOVO, via 0010)
│       ├── emae_thermal.cpp                         (NOVO, via 0010)
│       ├── emae_governor.h                          (NOVO, via 0010)
│       ├── emae_governor.cpp                        (NOVO, via 0010)
│       ├── emae_profile_switcher.h                  (NOVO, via 0011)
│       └── emae_profile_switcher.cpp                (NOVO, via 0011)
├── scripts/
│   ├── emae_bringup_check.sh                        (NOVO)
│   ├── emae_benchmark_collect.sh                    (NOVO)
│   └── emae_parse_log.py                            (NOVO)
├── tests/
│   ├── build19_policy.cpp                           (EXISTENTE)
│   ├── emae_governor_test.cpp                       (NOVO)
│   └── emae_profile_switcher_test.cpp               (NOVO)
├── .github/workflows/
│   └── emae-ci-gate.yml                             (NOVO)
├── benchmarks/
│   └── emae_session_*.csv                           (NOVO, gerado por script)
├── upstream/
│   └── PINNED_COMMIT                                (NOVO, hash do Eden)
└── docs/
    ├── EMAE_ARCHITECTURE.md                         (ESTE DOCUMENTO)
    ├── AUDIT_REPORT.md                              (EXISTENTE)
    ├── DEVICE_DETECTION_2412DPC0AG.md               (EXISTENTE)
    └── NIER_AUTOMATA_60FPS_PLAN.md                  (EXISTENTE)
```

### Contratos de Interface

#### Interface 1: EMAE::Thermal::Sampler → EMAE::CausalGovernor

```cpp
// emae_thermal.h
namespace EMAE::Thermal {
    struct Sample { int status; float cpu_clock_mhz; float gpu_clock_mhz; int64_t timestamp_ns; };
    class Sampler {
    public:
        void Start();
        void Stop();
        Sample Current() const;
        bool IsThrottling() const;
    };
}

// emae_governor.h
namespace EMAE {
    class CausalGovernor {
    public:
        Decision Decide(const Thermal::Sample& thermal, const X7Pro::Evidence& perf);
    };
}
```

**Contrato:** `CausalGovernor::Decide()` recebe amostra térmica + evidência de performance (do BUILD19) e retorna decisão. Não modifica estado global, apenas retorna decisão.

#### Interface 2: EMAE::CausalGovernor → RendererVulkan::Composite

```cpp
// renderer_vulkan.cpp (modificado por patch 0010)
void RendererVulkan::Composite(...) {
    auto thermal_sample = EMAE::Thermal::Current();
    auto perf_evidence = X7Pro::GetEvidence();
    auto decision = EMAE::CausalGovernor::Decide(thermal_sample, perf_evidence);
    
    if (decision.action == Action::ReduceResolution) {
        SetResolution(0.75f);
    }
    
    if (decision.admit_fg) {
        X7Pro::Admit();
    }
}
```

**Contrato:** `Composite()` chama `Decide()` antes de admitir FG. Se decisão é reduzir resolução, ajusta antes de renderizar.

#### Interface 3: EMAE::ProfileSwitcher → EMAE::CausalGovernor

```cpp
// emae_profile_switcher.h
namespace EMAE {
    class ProfileSwitcher {
    public:
        void Update(const X7Pro::Evidence& perf);
        Profile Current() const;
    };
}

// emae_governor.h
namespace EMAE {
    class CausalGovernor {
    public:
        Decision Decide(const Thermal::Sample& thermal, const X7Pro::Evidence& perf, Profile current_profile);
    };
}
```

**Contrato:** `ProfileSwitcher::Update()` é chamado a cada frame. Se perfil muda, `CausalGovernor::Decide()` recebe novo perfil e ajusta decisão.

---

## 4. Critérios Objetivos de Aceite e Rollback

### Aceite (todos devem ser verdadeiros)

| Critério | Métrica | Limiar | Como medir |
|----------|---------|--------|-----------|
| Device detection | `result=active` ou `result=waiting-for-mali-g720` | 100% das sessões | `adb logcat \| grep "MALI-FG"` |
| Governor transições | `PROBING → ACTIVE` em < 10s | 100% das sessões | `adb logcat \| grep "X7PRO-B19"` |
| p99 FrametimeLock | p99 < 33ms | ≥ 95% das amostras | CSV benchmark |
| Temperatura | ΔT ≤ 5°C após 10 min | 100% das sessões | CSV benchmark |
| Rollbacks automáticos | Ação revertida se p99 piora > 15% por 30s | 100% dos casos | Log `[EMAE-GOV] rollback` |
| CI gate | Patches aplicam sem erro | 100% dos commits | `git apply --check` |
| Shaders | `.comp` compilam sem erro | 100% dos commits | `glslangValidator` |

### Rollback (qualquer condição verdadeira → reverter patch)

| Condição | Ação | Como detectar |
|----------|------|---------------|
| p99 > 40ms por > 30s | Reverter patch 0010/0011, voltar para BUILD19 puro | CSV benchmark |
| Temperatura > 42°C por > 60s | Reverter patch 0010, desabilitar governor térmico | CSV benchmark |
| Device detection falha | Reverter patch 0007, diagnosticar com getprop | `adb logcat \| grep "device-mismatch"` |
| Oscilação de perfil > 2x/min | Aumentar histerese em patch 0011 ou desabilitar switcher | Log `[EMAE-PROFILE] switch` |
| Governor action loop (mesma ação repetida) | Reverter patch 0010, adicionar cooldown | Log `[EMAE-GOV] action=` |
| CI gate falha | Reverter patch novo, ajustar offsets | `git apply --check` error |

### Diagnóstico se `poco_x7` falhar no HyperOS 3.0

Se `adb logcat` mostra `result=device-mismatch`:

1. **Capturar getprop completo:**
   ```bash
   adb shell getprop > getprop_x7pro_hyperos3.txt
   ```

2. **Verificar propriedades críticas:**
   ```bash
   grep -E "ro.product.model|ro.product.brand|ro.board.platform|ro.soc.model" getprop_x7pro_hyperos3.txt
   ```

3. **Se `ro.product.model` não contém `2412DPC0AG`:**
   - HyperOS 3.0 pode usar model number diferente
   - Criar patch 0012 que adiciona novo model number ao matcher (não editar 0007)

4. **Se `ro.product.brand` não contém `poco` nem `xiaomi`:**
   - Patch 0007 já cobre com `Has(product, "2412dpc0a")` como alternativa
   - Se ainda falha, criar patch 0012 que adiciona `ro.product.vendor.model` ao matcher

5. **Se nada funcionar, forçar via setprop (requer root):**
   ```bash
   adb shell setprop ro.product.model "POCO X7 Pro"
   ```
   ⚠️ Não persiste após reboot.

---

## 5. Roteiro de Implementação em 3 PRs/Commits

### PR 1: Bring-up Auditável + CI Gate (menor risco)

**Commits:**
1. `Add EMAE bring-up validation script` — cria `scripts/emae_bringup_check.sh`
2. `Add EMAE CI gate workflow` — cria `.github/workflows/emae-ci-gate.yml`
3. `Add upstream PINNED_COMMIT file` — cria `upstream/PINNED_COMMIT` com hash `5d150cac5c6624fa6a0e94266846b75d91a6a5d0`

**Arquivos:**
- `scripts/emae_bringup_check.sh` (novo)
- `.github/workflows/emae-ci-gate.yml` (novo)
- `upstream/PINNED_COMMIT` (novo)
- `docs/EMAE_ARCHITECTURE.md` (este documento)

**Risco:** ZERO — não modifica patches existentes, apenas adiciona scripts/workflows standalone.

**Critério de merge:**
- ✅ Script roda sem erro em POCO X7 Pro real
- ✅ CI gate passa em todo push
- ✅ PINNED_COMMIT bate com hash usado nos workflows

**Tempo estimado:** 2 horas

---

### PR 2: Governor Térmico-Causal (médio risco)

**Commits:**
1. `Add EMAE thermal sampler module` — cria `src/common/android/emae_thermal.h/cpp` via patch 0010
2. `Add EMAE causal governor` — cria `src/common/android/emae_governor.h/cpp` via patch 0010
3. `Integrate EMAE governor with renderer` — modifica `renderer_vulkan.cpp` via patch 0010
4. `Add EMAE governor tests` — cria `tests/emae_governor_test.cpp`

**Arquivos:**
- `patches/0010-emae-thermal-causal-governor.patch` (novo)
- `tests/emae_governor_test.cpp` (novo)

**Risco:** MÉDIO — patch 0010 aplica após 0009. Se quebrar offset, ajustar hunk headers.

**Critério de merge:**
- ✅ Patch 0010 aplica com `--check` após 0003→0007→0009
- ✅ Governor emite log `[EMAE-GOV]` em sessão real
- ✅ Rollback automático funciona (simular thermal throttling com `adb shell dumpsys thermalservice`)
- ✅ Testes unitários passam

**Tempo estimado:** 8 horas

**Requer confirmação:**
- [ ] Mali-G720 expõe `gpu_clock_mhz` via alguma API? Se não, remover do `Thermal::Sample`
- [ ] `AThermal_getCurrentThermalStatus` retorna valores consistentes no HyperOS 3.0?
- [ ] `cpu_clock_mhz` via `/sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq` funciona sem root?

---

### PR 3: Profile Switcher + Benchmark CSV (maior impacto)

**Commits:**
1. `Add EMAE profile switcher module` — cria `src/common/android/emae_profile_switcher.h/cpp` via patch 0011
2. `Integrate profile switcher with renderer` — modifica `renderer_vulkan.cpp` via patch 0011
3. `Add EMAE benchmark collection scripts` — cria `scripts/emae_benchmark_collect.sh` + `scripts/emae_parse_log.py`
4. `Add EMAE profile switcher tests` — cria `tests/emae_profile_switcher_test.cpp`

**Arquivos:**
- `patches/0011-emae-profile-switcher.patch` (novo)
- `scripts/emae_benchmark_collect.sh` (novo)
- `scripts/emae_parse_log.py` (novo)
- `tests/emae_profile_switcher_test.cpp` (novo)
- `benchmarks/emae_session_*.csv` (gerado por script)

**Risco:** ALTO — patch 0011 aplica após 0010. Se quebrar offset, ajustar hunk headers. Profile switcher pode causar oscilação se histerese não for bem calibrada.

**Critério de merge:**
- ✅ Patch 0011 aplica com `--check` após 0003→0007→0009→0010
- ✅ Profile switcher emite log `[EMAE-PROFILE] switch` em sessão real
- ✅ Transições não oscilam > 2x/min
- ✅ CSV benchmark contém ≥ 300 amostras com p99 < 33ms em FrametimeLock
- ✅ Testes unitários passam

**Tempo estimado:** 12 horas

**Requer confirmação:**
- [ ] Qual limiar de p99 para transição Throughput → FrametimeLock? (sugestão: 40ms)
- [ ] Qual limiar de p99 para transição FrametimeLock → Throughput? (sugestão: 28ms)
- [ ] Resolution scale 0.75x é suficiente para NieR: Automata manter p99 < 33ms?
- [ ] FG deve ser suspenso em FrametimeLock ou mantido com governor CONSTRAINED?

---

## 6. Resumo Executivo

| Camada | Módulo | Risco | Impacto | PR |
|--------|--------|-------|---------|-----|
| 1 | Bring-up auditável | ZERO | Baixo (validação) | PR 1 |
| 2 | Governor térmico-causal | MÉDIO | Alto (rollback automático) | PR 2 |
| 3 | CI gate | ZERO | Médio (prevenção de regressão) | PR 1 |
| 4 | Profile switcher | ALTO | Alto (adaptação dinâmica) | PR 3 |
| 5 | Benchmark CSV | ZERO | Alto (dados falsificáveis) | PR 3 |

**Total estimado:** 22 horas de implementação + teste

**Dependências críticas:**
- PR 1 pode ser mergeado imediatamente (sem dependências)
- PR 2 requer PR 1 mergeado (CI gate valida patch 0010)
- PR 3 requer PR 2 mergeado (profile switcher usa governor térmico)

**Próximo passo:** implementar PR 1 (bring-up + CI gate) e validar em POCO X7 Pro real antes de prosseguir.
