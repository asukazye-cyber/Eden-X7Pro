# Plano de Modding NieR: Automata — Target 60 FPS no POCO X7 Pro

**Data:** 2027-01-01
**Hardware alvo:** POCO X7 Pro (Dimensity 8400-Ultra, Mali-G720 MC7, 12 GB LPDDR5X)
**Emulador:** Eden-X7Pro (fork auditado, BUILD19 telemetry/governor)
**Status do device detection:** ⚠️ **NÃO VERIFICADO** — pode estar inativo sem `getprop` real do aparelho.

---

## Premissa Crítica (leia antes de começar)

NieR: Automata Switch é **locked a 30 FPS no engine**. O jogo não foi projetado para 60 FPS — física, cutscenes, e alguns efeitos visuais podem quebrar. Aceitar isso é pré-requisito.

**O que este plano NÃO pode mudar:**
- O Mali-G720 MC7 tem ~50-60% do throughput do Adreno 740 (Snapdragon 8 Gen 2) em workloads típicos de emulação Switch.
- NieR: Automata em resolução nativa Switch (720p docked, 1280×720) já é **GPU-bound no Mali** — não é bottleneck de CPU ou shader compilation.
- Sem frame generation, 60 FPS **estável** em cenas complexas (cidade, arena com muitos inimigos) é **fisicamente improvável** no G720 MC7.
- Com frame generation (BUILD19 Mali FG), é possível levar a **saída visual a ~60 FPS percebido**, mas o render interno ainda corre a ~30 FPS real.

**O que este plano PODE fazer:**
- Reduzir a carga GPU para que o frametime real seja mais consistente (p99 < 33ms).
- Desbloquear o cap de 30 FPS no jogo (se existir) e aceitar que alguns sistemas quebram.
- Usar Mali FG para interpolar frames e levar o output visual a ~60 FPS.

---

## Plano de Modding em Camadas

### Camada 0: Baseline (sem mods) — Medição de Referência

**Objetivo:** estabelecer o frametime real sem mods para saber o que cada camada remove.

| Configuração | Valor |
|-------------|-------|
| Eden-X7Pro | BUILD19, Perfil A (Compatibilidade) |
| Resolução | 1x (1280×720 docked) |
| Mali FG | OFF |
| Async GPU | OFF (Perfil A) |
| Pipeline Workers | 2 |

**Protocolo de medição:**
1. Instalar o jogo (ROM legalmente dumpada do cartucho próprio).
2. Backup do save: copiar `nand/save/0000000000000000/` via Homebrew ou ADB se root.
3. Ir ao save point designado (ex: primeiro acesso à City Ruins).
4. Ativar "Detailed Performance Overlay" no Eden.
5. Gravar 5 min no mesmo percurso.
6. Exportar log Eden com `[X7PRO-B19-SUMMARY]`.
7. Preencher CSV:

```csv
date,apk_build,variant,location,resolution,graphics_mode,gpu_async,pipeline_workers,fg_on,fps_low,fps_average,fps_high,p99_frametime_ms,temperature_c,crashes,notes
```

**Se o baseline já tem p99 < 28ms e média > 28 FPS:** o jogo já corre perto de 30 FPS estável. Pule para Camada 5 (Mali FG).
**Se p99 > 40ms:** precisa das camadas 1-4 antes de tentar 60 FPS.

---

### Camada 1: Escala de Resolução / Render Scale

**Intervenção:** Configuração do emulador (não requer mod de arquivos do jogo).

| Configuração | Valor | Ganho esperado | Risco |
|-------------|-------|----------------|-------|
| Resolution Scale | 0.5x (640×360) | 75% menos fillrate + bandwidth | Imagem muito borrada. HUD pode ficar ilegível. |
| Resolution Scale | 0.75x (960×540) | 44% menos fillrate | Compromisso razoável. |
| Resolution Scale | 1x (1280×720) | 0% (baseline) | — |

**Como aplicar:**
- No Eden: Settings → Graphics → Resolution → Custom (0.5x ou 0.75x).
- **Nenhum arquivo do jogo é modificado.**

**Ganho realista:** Em 0.5x, espera-se que cenas pesadas (City Ruins com muitos NPCs) baixem de ~35ms para ~20ms de frametime. Cenas leves já estão OK.

**Risco de softlock:** Nenhum. Resolução é puramente visual.

**Rollback:** Voltar para 1x nas configurações.

---

### Camada 2: Sombras e Pós-Processamento

**Intervenção:** Configuração do emulador + possível mod de arquivos do jogo.

#### 2A. Via configuração do Eden (sem mod)

| Configuração | Valor | Ganho esperado | Risco |
|-------------|-------|----------------|-------|
| Shadow Quality | Low (se disponível) | ~5-10% GPU | Sombras em baixa resolução ou desativadas em objetos distantes. |
| Post-Processing | Off (se disponível) | ~3-8% GPU | Bloom, DOF, motion blur desativados. Jogo fica "plano". |
| Anti-Aliasing | Off | ~5% GPU | Serrilhado visível. |

**Nota:** NieR: Automata Switch **pode não expor** essas opções na UI do Eden porque o jogo controla internamente. Se não houver toggles, precisa de mod.

#### 2B. Via mod de arquivos do jogo [REQUER VERIFICAÇÃO]

**Hipótese (não verificada):** NieR: Automata Switch usa arquivos `.bntxa` (texturas), `.bfres` (modelos), e configurações de render em pacotes `.sarc` ou similares.

**O que procurar [REQUER VERIFICAÇÃO NO ARQUIVO]:**
1. **Extrair o ROM** com ferramentas como `hactool` ou `nxdumptool`.
2. **Inspecionar `romfs/`** — procurar arquivos de configuração de render (ex: `render_config.bin`, `postprocess.sarc`).
3. **Buscar strings** como "shadow", "dof", "bloom", "motion_blur" em arquivos de configuração.
4. **Hex editing** — [REQUER VERIFICAÇÃO] se houver flags de qualidade, podem ser valores como `01 00 00 00` (on) → `00 00 00 00` (off).

**Procedimento seguro:**
```bash
# Backup ANTES de qualquer mod
mkdir -p nier_backup
cp -r /path/to/romfs nier_backup/romfs_original

# Extrair ROM (exemplo conceitual — ferramenta real depende do formato)
# hactool -t xci nier.xci --outdir=extracted/

# Buscar strings de configuração
grep -r -i "shadow\|bloom\|dof" extracted/romfs/ | head -20
```

**Ganho realista:** Desativar shadows + DOF pode remover ~15-25% da carga GPU em cenas com muitos personagens.

**Risco de softlock:** BAIXO para sombras/DOF. ALTO para motion blur (pode afetar câmera em algumas cutscenes).

**Rollback:** Restaurar `romfs_original/` sobre `romfs/`.

---

### Camada 3: Texturas / Streaming / LOD

**Intervenção:** Mod de arquivos do jogo [REQUER VERIFICAÇÃO].

**Hipótese:** NieR: Automata pode usar streaming agressivo de texturas em mundo aberto (City Ruins, Desert). Reduzir resolução de texturas ou força LOD mais baixo pode aliviar bandwidth.

**O que procurar [REQUER VERIFICAÇÃO NO ARQUIVO]:**
1. Arquivos de textura: `*.bntxa`, `*.tex`, `*.xtx` no `romfs/`.
2. Arquivos de configuração de streaming: [REQUER VERIFICAÇÃO] se existem.
3. LOD bias: [REQUER VERIFICAÇÃO] se há parâmetro ajustável.

**Abordagem alternativa (sem mod de texturas):**
- Usar **texture filtering** do Eden (bilinear/trilinear) em vez de anisotrópico.
- **Não substituir texturas** por versões de menor resolução — isso requer reempacotamento do ROM e pode quebrar checksums.

**Ganho realista:** Reduzir anisotropic filtering de 16x para 2x pode remover ~5-10% de bandwidth. Insignificante comparado a shaders.

**Risco de softlock:** Nenhum se não modificar arquivos.

**Rollback:** Restaurar configurações do Eden.

---

### Camada 4: FPS Cap Unlock [REQUER VERIFICAÇÃO CRÍTICA]

**Intervenção:** Mod de arquivos do jogo ou patch de memória em tempo de execução.

**Atenção:** Esta camada é a **mais arriscada** e a **menos recomendada** sem verificação.

**Hipótese:** NieR: Automata Switch pode ter o FPS cap hardcoded em:
1. Código binário (`main` ou `rtld`) — instrução de branch ou constante.
2. Arquivo de configuração (`.ini`, `.xml`, `.bin`) no `romfs/` ou `exefs/`.

**O que procurar [REQUER VERIFICAÇÃO NO ARQUIVO]:**

#### 4A. Via Cheat Code (Eden/Ryujinx/Yuzu cheat engine)
```
# Exemplo conceitual — NÃO APLICAR sem verificar
[NieR: Automata 60 FPS Unlock]
main:
04000000 00ABCDEF 00000001  # [REQUER VERIFICAÇÃO] offset e valor
```

**Como obter o cheat code:**
1. Usar **Edizon** ou **Checkpoint** para dumpar a memória durante o gameplay.
2. Buscar por valores constantes (30, 60, 0.016, 0.033).
3. **Não funciona** se o jogo usa timing baseado em frame count, não wall-clock.

#### 4B. Via IPS/IPS32 Patch [REQUER VERIFICAÇÃO]
- Ferramentas como **ipswitch** ou **LayeredFS** podem aplicar patches.
- **Precisa de dump do `main` do jogo** e análise reversa (Ghidra/IDA) para encontrar o offset exato.

**Risco de softlock:** **MUITO ALTO**. NieR: Automata usa física baseada em frame count. 60 FPS pode causar:
- Personagens se movendo 2x mais rápido.
- Cutscenes dessincronizadas.
- Colisões quebradas.
- Scripted events pulando etapas.

**Se decidir tentar:**
1. Testar APENAS em áreas seguras (não em bosses ou eventos críticos).
2. Ter backup do save **antes** de ativar o mod.
3. Se o jogo travar ou behavior anômalo, desativar imediatamente.

**Minha recomendação:** **NÃO DESBLOQUEAR 60 FPS no engine.** Em vez disso, use Camada 5 (Mali FG) para levar o output visual a ~60 FPS mantendo o engine em 30 FPS.

---

### Camada 5: Mali Frame Generation (BUILD19)

**Intervenção:** Configuração do Eden-X7Pro (já implementado no fork).

| Configuração | Valor | Ganho esperado | Risco |
|-------------|-------|----------------|-------|
| Mali Native FG | ON | Output visual ~60 FPS percebido | Compute overhead 2-4ms por frame interpolado. |
| Governor | AUTO | Suspende FG se p99 > 50ms | Pode desativar FG em cenas pesadas. |
| Mode | Balanced | Compromisso motion/quality | Motion blur em objetos rápidos. |
| Target | 60 FPS | Tenta 60 FPS output | Se real < 25 FPS, FG não alcança 60. |

**Como aplicar:**
- No Eden-X7Pro: Settings → Frame Generation → Mali Native Frame Generation → ON.
- Settings → Device Optimization → FG Governor → AUTO.
- Settings → Device Optimization → Mali FG Target → 60 FPS.

**Pré-requisito:** Device detection ativo. Verificar logcat:
```bash
adb logcat | grep "MALI-FG"
# Deve aparecer: [MALI-FG] GPU detected: 'Mali-G720' ... profile=active
```

**Se device detection estiver inativo:**
- Aplicar Patch 1 do AUDIT_REPORT.md (adicionar model numbers ao matcher).
- OU forçar via ADB: `adb shell setprop ro.product.model "POCO X7 Pro"` (requer root e pode não persistir).

**Ganho realista:**
- Se o engine corre a 30 FPS estável (p99 < 33ms), Mali FG leva output visual a ~60 FPS.
- Se o engine corre a 25 FPS (p99 ~40ms), Mali FG leva output a ~50 FPS (governor suspende em picos).
- Se o engine corre a 20 FPS (p99 > 50ms), Mali FG **não alcança 60 FPS** e pode piorar frametime.

**Risco de artifacts:** Ghosting em movimentos rápidos, tearing em transições de câmera. Aceitável para o target.

**Rollback:** Desativar Mali FG nas configurações.

---

## Checklist de Verificação do Jogo

### Antes de qualquer mod:

- [ ] **Backup do save:**
  ```bash
  # Via Homebrew (Edizon/Checkpoint) ou ADB root
  adb pull /data/data/org.eden.mali.x7pro/files/nand/save/ nier_save_backup/
  ```

- [ ] **Backup do ROM:**
  ```bash
  cp nier_automatic.xci nier_automatic.xci.original
  ```

- [ ] **Dump de `getprop` para validar device detection:**
  ```bash
  adb shell getprop > getprop_x7pro.txt
  # Inspecionar: ro.product.model, ro.soc.model, ro.board.platform
  ```

- [ ] **Baseline measurement** (Camada 0):
  - 5 min de gameplay no mesmo save point.
  - Exportar log Eden com `[X7PRO-B19-SUMMARY]`.
  - Preencher CSV mínimo (ver seção "Integração com Eden-X7Pro").

### Antes de cada camada:

- [ ] Confirmar que a camada anterior não piorou p99 > 10%.
- [ ] Se piorou, rollback imediato.
- [ ] Se aplicou mod de arquivos, ter `romfs_original/` disponível para restaurar.

### Inspeção do ROM (Camada 2B, 3, 4):

- [ ] **Extrair ROM:**
  ```bash
  # Exemplo conceitual — ferramenta real depende do formato do dump
  hactool -t xci nier.xci --outdir=extracted/
  ```

- [ ] **Listar estrutura:**
  ```bash
  tree extracted/romfs/ | head -50
  find extracted/romfs/ -name "*.bin" -o -name "*.sarc" -o -name "*.ini" | head -30
  ```

- [ ] **Buscar strings de configuração:**
  ```bash
  grep -r -i "shadow\|bloom\|dof\|fps\|framerate" extracted/romfs/ | head -20
  ```

- [ ] **Documentar descobertas** [REQUER VERIFICAÇÃO NO ARQUIVO]:
  - Se encontrar arquivo de configuração de render, anotar caminho e estrutura.
  - Se encontrar flags de qualidade, anotar offset e valores testados.
  - **NÃO assumir formato sem inspecionar.**

### Rollback seguro:

- [ ] Se algo quebrar, restaurar ROM original:
  ```bash
  rm -rf extracted/romfs/
  cp -r nier_backup/romfs_original extracted/romfs/
  ```

- [ ] Se o save corromper, restaurar backup:
  ```bash
  adb push nier_save_backup/ /data/data/org.eden.mali.x7pro/files/nand/save/
  ```

---

## Integração com o Baseline Eden-X7Pro

### Configuração do BUILD19 para não mascarar frame pacing quebrado

**Problema:** Se o mod de FPS desbloquear o engine para 60 FPS mas o GPU não alcançar, o Mali FG vai tentar interpolar frames de uma fonte instável, piorando artifacts.

**Solução:** Configurar o governor para ser **conservador** com mods de FPS.

| Configuração | Valor | Justificativa |
|-------------|-------|---------------|
| Governor | AUTO | Suspende FG se real p99 > 50ms. |
| Mali FG Target | 60 FPS | Target visual. |
| Mali FG Mode | Balanced | Não usar Quality (muito GPU overhead). |
| Detailed Performance Overlay | ON | Ver métricas reais. |

**O que monitorar no log Eden:**

```bash
adb logcat | grep "X7PRO-B19"
```

Procurar:
```
[X7PRO-B19-SUMMARY]
REAL (last <=300 intervals)
  p50: 33.35 ms  p95: 34.10 ms  p99: 35.20 ms
  1% low: 28.4 FPS
  Produced: 150  Presented: 148
SYNTHETIC (FG)
  Attempted: 148  Submitted: 140  Presented: 138  Dropped: 10
  Bottleneck: BALANCED
```

**CSV mínimo antes de aprovar um patch:**

```csv
date,apk_build,mod_layer,location,resolution,fg_on,fps_p50_ms,fps_p95_ms,fps_p99_ms,fps_1pct_low,temperature_c,crashes,artifacts,notes
2027-01-01,BUILD19,baseline,City Ruins,1x,OFF,33.35,34.10,35.20,28.4,38,0,none,reference
2027-01-01,BUILD19,layer1-res0.5x,City Ruins,0.5x,OFF,22.10,23.50,25.00,40.0,36,0,none,expected gain
2027-01-01,BUILD19,layer1+FG,City Ruins,0.5x,ON,22.10,23.50,25.00,40.0,39,0,ghosting,FG adds ~2ms
```

**Critério de aprovação:**
- p99 **não piorou** > 10% vs. camada anterior.
- Temperatura **não subiu** > 3°C vs. baseline.
- Zero crashes em 10 min de teste.
- Se artifacts visuais são aceitáveis (ghosting OK, tearing NÃO OK).

---

## Critério de Parada Honesto

### Quando 60 FPS estável é **inviável** sem frame gen:

| Leitura | Interpretação | Ação |
|---------|---------------|------|
| p99 > 40ms **consistente** (não picos) | GPU não alcança 25 FPS real. 60 FPS output é impossível mesmo com FG. | Reduzir resolução para 0.5x OU aceitar 30 FPS estável. |
| p99 > 50ms por > 30s | GPU está thermal throttling ou bottleneck severo. | Parar. Resolver térmica (cooldown, remover case) OU reduzir resolução. |
| Temperatura > 42°C e clock CPU caiu > 30% | Thermal throttling ativo. FG vai piorar. | Parar. Deixar esfriar. Não insistir. |
| Mali FG governor **sempre em DISABLED_TEMPORARILY** | Real frame muito instável. FG não consegue interpolar. | Aceitar 30 FPS real. FG não é mágica. |

### Trade-offs aceitáveis:

| Target | Configuração | Resultado esperado | Aceitável? |
|--------|-------------|-------------------|-----------|
| 60 FPS real no engine | Camada 4 (unlock) + Camada 1-3 | **Alto risco de softlock. NÃO RECOMENDADO.** | ❌ |
| 60 FPS output visual | Camada 1-3 + Camada 5 (FG) | 30 FPS real + interpolação. Ghosting em motion. | ✅ |
| 30 FPS real estável | Camada 1-3, FG OFF | p99 < 33ms, zero artifacts. | ✅✅ (melhor) |

### Quando desistir de 60 FPS:

Se após aplicar Camada 1-3 (resolução 0.5x, sombras off, texturas reduzidas):
- p99 **ainda > 40ms**,
- e temperatura > 40°C,
- e Mali FG não alcança 50 FPS output,

**Conclusão honesta:** O Mali-G720 MC7 não tem throughput suficiente para NieR: Automata a 60 FPS (real ou interpolado) em resolução jogável (≥ 0.75x).

**Alternativa aceitável:** 30 FPS estável com resolução 1x e gráficos completos. Isso é melhor que 60 FPS instável com artifacts.

---

## Resumo Executivo

| Camada | Intervenção | Ganho GPU | Risco | Recomendado? |
|--------|-------------|-----------|-------|--------------|
| 0 | Baseline measurement | 0% | Nenhum | ✅ Obrigatório |
| 1 | Resolução 0.5x-0.75x | 44-75% | Nenhum | ✅ |
| 2 | Sombras/DOF off [REQUER VERIFICAÇÃO] | 15-25% | Baixo (se sem mod) | ✅ Se disponível |
| 3 | Texturas/LOD | 5-10% | Nenhum | ⚠️ Ganho marginal |
| 4 | FPS unlock [REQUER VERIFICAÇÃO CRÍTICA] | 0% (pode piorar) | **MUITO ALTO** | ❌ NÃO RECOMENDADO |
| 5 | Mali FG ON | 0% (output ~60 FPS) | Ghosting | ✅ Se real ≥ 25 FPS |

**Target realista:** 30 FPS real estável (p99 < 33ms) + Mali FG = ~60 FPS output visual com ghosting aceitável.

**60 FPS real no engine:** Inviável no Mali-G720 MC7 sem mods que quebram física/cutscenes. **Não vale o risco.**
