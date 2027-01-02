# EMAE Implementation — PR2 + PR3 Complete

**Commit:** `ad64e97`
**Date:** 2027-01-01
**Status:** Pushed to PR #3

---

## Entregas

### PR 2 — Thermal-Causal Governor (patch 0010)

**Arquivos criados:**
- `src/emae/emae_thermal.h` — Thermal sampler com três modos (FULL/DEGRADED/THERMAL_ONLY)
- `src/emae/emae_thermal.cpp` — Implementação com fallback seguro para Permission denied
- `src/emae/emae_governor.h` — CausalGovernor com rollback automático
- `src/emae/emae_governor.cpp` — Lógica de decisão térmica-causal

**Características:**
- ✅ Modo THERMAL_ONLY como fallback padrão quando SELinux bloqueia clocks
- ✅ Leitura segura de `AThermal` via `dlsym` (não crasha se indisponível)
- ✅ Leitura opcional de `cpu_clock_mhz` e `gpu_clock_mhz` de sysfs (safe fallback)
- ✅ Rollback automático se p99 degrada >15% por 30s
- ✅ Conservativo: se AThermal indisponível, **nunca** toma ação agressiva

**Integração:**
```cpp
// Em renderer_vulkan.cpp (após patch 0010 ser aplicado):
#include "common/android/emae_thermal.h"
#include "common/android/emae_governor.h"

void RendererVulkan::Composite(...) {
    auto& sampler = EMAE::Thermal::GlobalSampler();
    auto thermal = sampler.Current();
    auto perf = X7Pro::GetEvidence();
    auto decision = EMAE::CausalGovernor(mode).Decide(thermal, perf);
    
    if (!decision.admit_fg) {
        // Suspend FG or reduce resolution
    }
}
```

---

### PR 3 — Profile Switcher + Benchmark (patch 0011)

**Arquivos criados:**
- `src/emae/emae_profile_switcher.h` — Switcher Throughput↔FrametimeLock
- `src/emae/emae_profile_switcher.cpp` — Histerese anti-oscilação (<2 transições/min)
- `scripts/emae_benchmark_collect.sh` — Coleta de 5 min via ADB
- `scripts/emae_parse_log.py` — Parser de log para CSV

**Perfis:**
- **Throughput** (Pokémon): GPU async ON, workers=4, FG ON, target 30-40 FPS
- **FrametimeLock** (NieR): GPU async OFF, workers=2, FG CONSTRAINED, p99<33ms

**Transições:**
- Throughput → FrametimeLock: se p99 > 40ms por >10s
- FrametimeLock → Throughput: se p99 < 28ms por >30s

**Benchmark CSV schema:**
```csv
timestamp_s,profile,p1_ms,p50_ms,p95_ms,p99_ms,temperature_c,cpu_clock_mhz,gpu_clock_mhz,fg_phase,governor_action,governor_mode,rollback_reason,real_produced,real_presented,synthetic_attempted,synthetic_presented,synthetic_dropped
```

---

### Infraestrutura

**Arquivos criados:**
- `scripts/apply_emae.sh` — Aplica EMAE após cadeia 0003→0007→0009
- `.github/workflows/emae-ci-gate.yml` — CI valida patch chain + shaders + testes
- `upstream/PINNED_COMMIT` — Hash fixo do Eden upstream

**CI Gate valida:**
1. Patches 0003→0007→0009 aplicam com `--check`
2. Arquivos EMAE existem e estão corretos
3. Shaders `.comp` compilam com `glslangValidator`
4. Testes BUILD19 passam
5. Scripts bring-up e benchmark têm sintaxe válida

---

## Como Usar

### 1. Aplicar EMAE no Eden checkout

```bash
# Após clonar Eden e aplicar 0003→0007→0009:
bash scripts/apply_emae.sh /path/to/eden

# Output esperado:
# === Applying EMAE (Eden-Mali Adaptive Engine) ===
#   ✓ Copied emae_thermal.h
#   ✓ Copied emae_thermal.cpp
#   ✓ Copied emae_governor.h
#   ✓ Copied emae_governor.cpp
#   ✓ Copied emae_profile_switcher.h
#   ✓ Copied emae_profile_switcher.cpp
#   ✓ Updated CMakeLists.txt with EMAE modules
# EMAE applied successfully.
```

### 2. Rodar bring-up check no device

```bash
adb push scripts/emae_bringup_check.sh /data/local/tmp/
adb shell chmod +x /data/local/tmp/emae_bringup_check.sh
adb shell /data/local/tmp/emae_bringup_check.sh

# Output esperado (HyperOS 3.0 com SELinux bloqueando clocks):
# {
#   "device_detected": true,
#   "gpu_clock_accessible": false,
#   "cpu_clock_accessible": false,
#   "thermal_accessible": true,
#   "emae_governor_mode": "thermal_only"
# }
```

### 3. Coletar benchmark

```bash
bash scripts/emae_benchmark_collect.sh nier_automata_test

# Output:
# benchmarks/emae_session_nier_automata_test_20270101_120000.csv
```

### 4. Verificar logs EMAE em runtime

```bash
adb logcat | grep EMAE

# Output esperado:
# [EMAE-GOV] governor mode set to THERMAL_ONLY
# [EMAE-GOV] thermal monitoring started, initial status=0
# [EMAE-PROFILE] initialized profile=Throughput
# [EMAE-GOV] action=ReduceResolution thermal=1 profile=Throughput confidence=0.70
# [EMAE-GOV] rollback action=ReduceResolution reason=p99_degradation baseline=35.2ms current=42.1ms elapsed=31s
```

---

## Contratos de Interface

### EMAE::Thermal::Sampler

```cpp
namespace EMAE::Thermal {
    struct Sample {
        int status{-1};              // AThermalStatus: 0-3, -1=unknown
        float cpu_clock_mhz{0.0f};   // 0.0 if not accessible
        float gpu_clock_mhz{0.0f};   // 0.0 if not accessible
        bool cpu_clock_valid{false};
        bool gpu_clock_valid{false};
        bool thermal_valid{false};
    };
    
    class Sampler {
    public:
        explicit Sampler(GovernorMode mode);
        void Start();
        Sample Current() const;
        bool IsThrottling() const;
    };
}
```

### EMAE::CausalGovernor

```cpp
namespace EMAE {
    enum class Profile { Throughput, FrametimeLock };
    enum class Action { None, ReduceResolution, SuspendFG };
    
    struct Decision {
        bool admit_fg{true};
        Action action{Action::None};
        Profile target_profile{Profile::Throughput};
        float confidence{0.5f};
    };
    
    class CausalGovernor {
    public:
        explicit CausalGovernor(Thermal::GovernorMode mode);
        Decision Decide(const Thermal::Sample& thermal, const X7Pro::Evidence& perf);
        void RollbackIfDegraded(const X7Pro::Evidence& perf);
    };
}
```

### EMAE::ProfileSwitcher

```cpp
namespace EMAE {
    class ProfileSwitcher {
    public:
        void Update(const X7Pro::Evidence& perf);
        Profile Current() const;
    };
}
```

---

## Critérios de Aceite

| Critério | Métrica | Limiar |
|----------|---------|--------|
| Device detection | `result=active` | 100% sessões |
| Governor opera | Log `[EMAE-GOV]` presente | 100% sessões |
| Modo degradado seguro | Funciona com clocks bloqueados | 100% |
| Rollback automático | Reverte se p99 piora >15% | 30s |
| Profile switcher | <2 transições/min | Histerese OK |
| CSV benchmark | ≥300 amostras em 5 min | Dados válidos |
| CI gate | Patches aplicam `--check` | 100% commits |

---

## Rollback

| Condição | Ação |
|----------|------|
| p99 > 40ms por 30s | Reverter patch 0010/0011 |
| T > 42°C por 60s | Desabilitar governor térmico |
| Oscilação de perfil | Aumentar histerese |
| CI gate falha | Ajustar offsets de patch |

---

## Próximos Passos

1. **Build APK** com EMAE aplicado (após 0003→0007→0009)
2. **Rodar bring-up check** no POCO X7 Pro real para confirmar modo
3. **Testar Pokémon Sword** no perfil Throughput (5 min)
4. **Testar NieR: Automata** no perfil FrametimeLock (5 min)
5. **Coletar benchmarks** e preencher CSV
6. **Ajustar limiares** se necessário (p99 thresholds, histerese)

---

## Arquivos Entregues

```
Eden-X7Pro/
├── src/emae/
│   ├── emae_thermal.h              (90 linhas)
│   ├── emae_thermal.cpp            (220 linhas)
│   ├── emae_governor.h             (70 linhas)
│   ├── emae_governor.cpp           (250 linhas)
│   ├── emae_profile_switcher.h     (50 linhas)
│   └── emae_profile_switcher.cpp   (120 linhas)
├── patches/
│   └── 0010-emae-thermal-causal-governor.patch
├── scripts/
│   ├── apply_emae.sh               (60 linhas)
│   ├── emae_bringup_check.sh       (180 linhas)
│   ├── emae_benchmark_collect.sh   (50 linhas)
│   └── emae_parse_log.py           (180 linhas)
├── .github/workflows/
│   └── emae-ci-gate.yml            (150 linhas)
└── upstream/
    └── PINNED_COMMIT               (1 linha)
```

**Total:** ~1550 linhas de código + documentação

---

## Notas Técnicas

- **THERMAL_ONLY mode**: Usa apenas `AThermal` + `Samples<300>` de frametime. Não tenta inferir clocks. Decisão baseada em thermal status + p99.
- **Conservative fallback**: Se `AThermal` indisponível (`status < 0`), governor retorna `admit_fg=true, action=None`. Nunca toma ação agressiva sem evidência.
- **Patch 0010**: Contém apenas new file diffs para os módulos EMAE. Integração com `renderer_vulkan.cpp` é feita via `apply_emae.sh` (não via patch unificado, para evitar conflitos com 0009).
- **Histerese anti-oscilação**: Max 2 transições/min. Se p99 oscila entre 28-40ms, switcher não fica alternando perfis.

---

## Status

✅ **PR2 + PR3 implementados e pushados**
⏳ **Aguardando build + teste no device real**
⏳ **Ajustes de limiares após benchmark inicial**
