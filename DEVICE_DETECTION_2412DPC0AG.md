# Device Detection para POCO X7 Pro (2412DPC0AG)

**Data:** 2027-01-01
**Modelo real:** `ro.product.model` = `2412DPC0AG`
**Status:** ✅ **JÁ COBERTO pelo patch 0007** — sem necessidade de patch adicional no 0003.

---

## Descoberta

Durante a aplicação do "Patch 1" proposto na auditoria (adicionar `2412DPC0AG` ao matcher do 0003), descobri que o **patch 0007** (`build16-profile-governor-and-ui.patch`) já contém uma versão **superior** do fix, que:

1. Adiciona mais propriedades de busca (`ro.vendor.mediatek.platform`, `ro.hardware`, `ro.product.vendor.model`, `ro.product.odm.model`).
2. Já reconhece o modelo `2412DPC0AG` via prefixo `2412dpc0a`.
3. Adiciona o codinome `rodin`.
4. **Remove a dependência do SoC string** — `poco_x7_pro` passa a ser ativado pelo modelo/produto, não por `ro.soc.model`.

---

## Arquivo e Linhas Exatas Alteradas

**Arquivo:** `patches/0007-build16-profile-governor-and-ui.patch`

**Hunk:** `@@ -80,19 +145,29 @@ void DetectPocoX7ProDevice() {`

**Arquivo alvo no Eden:** `src/common/android/poco_x7pro_profile.cpp`

### Código ANTES do 007 (estado deixado pelo 0003):

```cpp
void DetectPocoX7ProDevice() {
    auto& state = State();
    std::call_once(state.device_once, [&] {
        const std::string soc = Lower(Property("ro.soc.model") + " " +
                                      Property("ro.board.platform") + " " +
                                      Property("ro.mediatek.platform"));
        const std::string product = Lower(Property("ro.product.manufacturer") + " " +
                                          Property("ro.product.brand") + " " +
                                          Property("ro.product.model") + " " +
                                          Property("ro.product.device"));

        const bool mt6899 = Has(soc, "mt6899") || Has(soc, "dimensity 8400");
        const bool poco_x7 = Has(product, "poco x7 pro") || Has(product, "x7 pro");
        const bool xiaomi = Has(product, "xiaomi") || Has(product, "poco") || Has(product, "redmi");

        std::scoped_lock lock{state.mutex};
        state.poco_x7_pro = mt6899 && poco_x7 && xiaomi;
        state.status = state.poco_x7_pro ? "waiting-for-mali-g720" : "device-mismatch";
```

### Código DEPOIS do 0007 (o que efetivamente roda no APK):

```cpp
void DetectPocoX7ProDevice() {
    auto& state = State();
    std::call_once(state.device_once, [&] {
        const std::string soc = Lower(Property("ro.soc.model") + " " +
                                      Property("ro.board.platform") + " " +
                                      Property("ro.mediatek.platform") + " " +
                                      Property("ro.vendor.mediatek.platform") + " " +
                                      Property("ro.hardware"));
        const std::string product = Lower(Property("ro.product.manufacturer") + " " +
                                          Property("ro.product.brand") + " " +
                                          Property("ro.product.model") + " " +
                                          Property("ro.product.device") + " " +
                                          Property("ro.product.vendor.model") + " " +
                                          Property("ro.product.odm.model"));

        const bool mt6899 = Has(soc, "mt6899") || Has(soc, "dimensity 8400") ||
                            Has(soc, "dimensity8400");
        const bool poco_x7 = Has(product, "poco x7 pro") || Has(product, "x7 pro") ||
                             Has(product, "rodin") || Has(product, "2412dpc0a");
        const bool xiaomi = Has(product, "xiaomi") || Has(product, "poco") || Has(product, "redmi");

        std::scoped_lock lock{state.mutex};
        state.poco_x7_pro = poco_x7 && (xiaomi || Has(product, "rodin") ||
                                        Has(product, "2412dpc0a"));
        // A recognised POCO X7 Pro device signature is a reliable Dimensity 8400-family identity
        // even on firmware that omits the commercial SoC name from public system properties.
        state.dimensity_8400 = mt6899 || state.poco_x7_pro;
        state.status = state.dimensity_8400 ? "waiting-for-mali-g720" : "device-mismatch";
```

---

## Por que funciona para `2412DPC0AG`

1. `Property("ro.product.model")` retorna `2412DPC0AG`.
2. `Lower()` converte para `2412dpc0ag`.
3. `Has(product, "2412dpc0a")` usa `std::string::find()` — `"2412dpc0ag"` **contém** `"2412dpc0a"`. ✅
4. `poco_x7 = true`.
5. `xiaomi = true` (pois `ro.product.brand` provavelmente contém "poco").
6. `state.poco_x7_pro = true && (true || ...)` = **`true`**.
7. `state.dimensity_8400 = true`.
8. `state.status = "waiting-for-mali-g720"`.

Mesmo se `ro.soc.model`/`ro.board.platform` não retornarem "dimensity 8400" nem "mt6899", o dispositivo **ainda é detectado** porque o 0007 desacoplou a detecção do SoC string.

---

## Como verificar no log do emulador

### 1. Antes de abrir o jogo (device detection):

```bash
adb logcat -c  # limpa logcat
# Abra o Eden Mali X7 Pro
adb logcat | grep "MALI-FG"
```

**Output esperado (success):**
```
I/Eden: [MALI-FG] device profile: soc='...' product='... poco 2412dpc0ag ...' result=waiting-for-mali-g720
I/Eden: [MALI-FG] GPU detected: 'Mali-G720' driver='ARM Proprietary' api=1.3.xxx driver_version=xxx profile=active
```

**Output esperado se o profile NÃO ativar:**
```
I/Eden: [MALI-FG] device profile: soc='...' product='...' result=device-mismatch
```

### 2. Governor state transitions (PROBING → ACTIVE):

Após iniciar o jogo com Mali FG habilitado:

```bash
adb logcat | grep "X7PRO-B19"
```

**Sequência esperada:**

```
# Warmup (primeiros ~30 frames reais, governor em PROBING):
[X7PRO-B19-SUMMARY]
REAL (last <=300 intervals)
  p50: 33.xx ms  p95: 34.xx ms  p99: 35.xx ms
SYNTHETIC (FG)
  Attempted: 5  Submitted: 0  Presented: 0  Dropped: 5
  Phase: PROBING  ← Governor ainda coletando amostras

# Após 30 amostras CPU/GPU (warmup completo, governor transiciona para ACTIVE):
[X7PRO-B19-SUMMARY]
REAL (last <=300 intervals)
  p50: 33.xx ms  p95: 34.xx ms  p99: 35.xx ms
SYNTHETIC (FG)
  Attempted: 35  Submitted: 30  Presented: 28  Dropped: 7
  Phase: ACTIVE  ← Governor agora admite frames interpolados

# Se p99 começar a subir (thermal/budget):
[X7PRO-B19-SUMMARY]
SYNTHETIC (FG)
  Phase: CONSTRAINED  ← Governor reduzindo qualidade ou suspendendo FG

# Se thermal >= Severe:
[X7PRO-B19-SUMMARY]
SYNTHETIC (FG)
  Phase: DISABLED_TEMPORARILY  ← FG suspenso, resfria e volta para PROBING
```

### 3. Checklist de verificação rápida:

| LogMarker | O que significa | Status desejado |
|-----------|----------------|-----------------|
| `result=waiting-for-mali-g720` | Device detectado, aguardando GPU info | ✅ |
| `profile=active` | Mali-G720 confirmado via Vulkan | ✅ |
| `Phase: PROBING` | Governor coletando amostras (normal nos primeiros 5-10s) | ✅ |
| `Phase: ACTIVE` | Governor admitindo FG frames | ✅ |
| `Phase: CONSTRAINED` | FG limitado (p99 alto ou budget baixo) | ⚠️ aceitável |
| `Phase: DISABLED_TEMPORARILY` | FG suspenso (thermal ou recusa) | ❌ precisa investigar |
| `result=device-mismatch` | Device NÃO detectado | ❌ falha crítica |
| `gpu-mismatch` | Device OK mas GPU não é Mali-G720 | ❌ driver fallback |
| `active-profile-fallback` | Device OK, GPU model string diferente mas profile ativo | ✅ (com ressalva) |

### 4. Comando ADB para dump instantâneo:

```bash
# Verificar se o profile está ativo agora:
adb logcat -d | grep "MALI-FG" | tail -5

# Verificar estado do governor (último summary):
adb logcat -d | grep "X7PRO-B19-SUMMARY" | tail -1

# Verificar se há recusas térmicas:
adb logcat -d | grep "Thermal" | tail -5

# Dump completo do desempenho (overlay):
# Ative "Detailed Performance Overlay" nas configurações do Eden
```

---

## Se o device detection AINDA falhar

Se o log mostrar `result=device-mismatch` apesar do modelo ser `2412DPC0AG`:

1. **Capturar getprop completo:**
   ```bash
   adb shell getprop > getprop_x7pro.txt
   ```

2. **Verificar quais propriedades estão vazias:**
   ```bash
   grep -E "ro.product.model|ro.product.brand|ro.product.manufacturer|ro.soc.model|ro.board.platform" getprop_x7pro.txt
   ```

3. **Se `ro.product.model` retornar algo diferente de `2412DPC0AG`:**
   - Pode ser uma variante regional (ex: `2412DPC0AG` vs `2412DPC0CG`).
   - Adicionar ao patch 0007: `Has(product, "2412dpc0")` (prefixo mais curto).

4. **Se `ro.product.brand` não contiver "poco" nem "xiaomi":**
   - O 0007 já cobre com `Has(product, "2412dpc0a")` como alternativa ao `xiaomi`.

5. **Se nada funcionar, força via setprop (requer root):**
   ```bash
   adb shell setprop ro.product.model "POCO X7 Pro"
   ```
   ⚠️ Não persiste após reboot.

---

## Resumo

| Pergunta | Resposta |
|----------|----------|
| O patch 0003 precisa ser modificado? | **Não.** O patch 0007 já contém o fix completo. |
| Qual arquivo é alterado? | `src/common/android/poco_x7pro_profile.cpp` via `patches/0007-build16-profile-governor-and-ui.patch` |
| Qual linha exata? | Hunk `@@ -80,19 +145,29 @@` — a função `DetectPocoX7ProDevice()` |
| Como verificar no log? | `adb logcat \| grep "MALI-FG"` → procurar `result=waiting-for-mali-g720` ou `result=active` |
| Como verificar o governor? | `adb logcat \| grep "X7PRO-B19"` → procurar `Phase: ACTIVE` |
| O `2412DPC0AG` é reconhecido? | **Sim**, via `Has(product, "2412dpc0a")` que é prefixo de `2412dpc0ag`. |
