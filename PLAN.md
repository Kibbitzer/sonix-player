# PLAN — Tema Metro + capa no control centre (Sonix Player fork Tartarus6)

Escopo: somente `/home/lucas/Projetos/sonix-player`. Não tocar em `hiby-sonix-ytm`. Sem deps novas. Host: `make host` em `sonix-player/`.

## Ordem de execução vigente (atualizada 2026-12-24)

**Estado em 2026-12-24:** Revs 48–51 concluídas. Rev 52 implementada (6 features com toggles + seletor pré-boot Sonix OS/Rockbox); pack `r1.upt` gerado; cópia para SD pendente de cartão HiBy montado.

**Histórico (ordem aprovada em 2026-12-22):**

0. **Notas e review das Revs 7-16** — FEITO 2026-12-22 (ver Rev 27 no fim).
1. **YTM via porte ap80** — Rev 18 (primeiro).
2. **Menu text mode + smooth animations** — Rev 23.
3. **Visualizer do sonix-visualiser (todos os modos)** — Rev 24 (item visualizer; gate de áudio/RAM antes).
4. **Icon packs + fontes do ap80 + IBM Plex Sans Condensed** — Rev 20 (sem Glass).
5. **SimpleDark** — Rev 24 (opção separada).
6. **iPod playback view** — Rev 24.
7. **Glass Skin** — Rev 20 (engine de skin inteira + 28 temas); **só por último**, a não ser que o usuário desista.

Já implementado: Rev 19 (build/firmware), Rev 21 (album grid), Rev 22 (playlists `SDM3U_`), Rev 24 item 6 parcial (capas + coverflow delta), Rev 25 (fundo de lyrics), Rev 26 (grid só capas).

## Item 1 — Tema "Metro" (preto + tiles coloridas)

Arquivos:
- `sonix-player/src/gui/shell/theme.h`, `theme.c`
- `sonix-player/src/gui/settings/appearance.c`
- `sonix-player/src/gui/shell/gridpage.c`

Fazer:
1. Novo preset `metro` em `theme.c` (terceira opção ao lado de dark/light, persistida no config):
   - `screen_bg` #000000, `panel` #000000, `surface` #0A0A0A (tiles sem cor), `surface_pressed` #1F1F1F, `cover_bg` #0A0A0A, `text_primary` #FFFFFF, `text_secondary` #B0B0B0, `accent` #0078D7 (azul Metro), `dark = true`.
   - Raio de canto dos tiles = 0 px (Metro é quadrado) no modo metro; cards/listas continuam legíveis.
2. Tiles coloridas estilo Metro (paleta oficial: azul #0078D7, verde #00B294, laranja #F7630C, roxo #8764B8, teal #00ABA9, vermelho #E81123, magenta #D80073, lima #498205). Aplicar por índice em `gridpage.c` (`add_tile`) quando tema = metro, com recolor/contraste de ícone e texto branco (#FFFFFF), inclusive nos grids de páginas (streaming, wireless, etc. usam `gridpage_build`); registrar refresh no `theme_register_refresh`.
3. `appearance.c`: expor opção Metro (lista/3 pills ou equivalente ao controle atual de dark/light). Preservar dark/light existentes.
4. `theme_enabled` API: `bool theme_is_metro(void)`; reload repinta estilo compartilhado (`theme_style_card` etc.) e chama callbacks.

Não fazer: textura, sombra, gradiente, blur, animação de tile (custo RAM/CPU). Não quebrar dark/light.

Aceite: `make host -j$(nproc)` exit 0; selecionar Metro em Settings > Appearance deixa fundo preto e os 6 tiles do menu principal coloridos; trocar para dark/light restaura; nenhum vazamento/crash em 5 min.

## Item 2 — Control centre: capa à esquerda, info/controles à direita

Arquivo principal: `sonix-player/src/gui/shell/quickpanel.c`; loader: `src/gui/nowplaying/cover.h` / `coverloader.c`.

Medidas atuais (R1 480x800, `padding=15`, `top_bar_height=44`):
- card_w = 450; card_h = 334; conteúdo interno (pad 20) = 410 x 294.
- R3 Pro II (480x720): card_h = 294; interno = 410 x 254.
- Card np hoje é coluna única (`quickpanel.c:2237-2325`): título, artista, transporte 348 px de largura.

Fazer:
1. `np_card`: flex `LV_FLEX_FLOW_ROW`, alinhamento centro-esquerda, gap 16, pad interno manter CARD_PADDING (20).
2. Capa à esquerda: `lv_image` quadrada **176 x 176 px** (cabe nos dois painéis; < metade de 450/2=225), cantos 0–4 px, fallback `theme()->cover_bg` quando sem capa/rádio.
   - Carregar com API existente (`cover_load_for_file` / `cover_load_shared`, box 176x176) em worker/assíncrono; nunca decodificar na thread da UI; só recarregar quando `state.current_file` mudar; liberar buffer anterior. Cache em arquivo já existente (`cover_set_cache_dir`).
3. Coluna direita (largura ≈ 218 px): título (fonte atual ou `font_ui_22`, scrolltext), artista (`font_ui_22`/dim), transporte.
   - Redimensionar botões para caber em 218 px: play 72, prev/next 60, repeat/star 44–48 (duas linhas se necessário: transporte numa linha, repeat+star em linha curta abaixo). Manter hidden/disabled de rádio/estação e callbacks atuais.
   - `np_card_clicked_cb` já ignora cliques no transporte via coords de `np_transport`; garantir que continua funcionando (capa/área vazia abre Now Playing, controles não).
4. Repintar no theme refresh (cores de texto/fundo) e atualizar no `refresh_now_playing_card`.

Não fazer: capa grande, decode síncrono, nova thread por poll, alterar layout dos outros cards (controls_card) ou o gesto de expandir.

Aceite: `make host -j$(nproc)` exit 0; abrir control centre com música local mostra capa 176 px à esquerda e controles à direita sem sobreposição; trocar de faixa atualiza a capa; sem faixa mostra placeholder; R1 480x800 e R3PII 480x720 não cortam; crash-free.

## Verificação final
- `cd /home/lucas/Projetos/sonix-player/sonix-player && make host -j$(nproc)` exit 0.
- `git -C /home/lucas/Projetos/sonix-player diff --stat` restrito aos arquivos acima.
- Sem artefatos/segredos novos; sem commit.

## Revisão 1 (feedback do usuário)

Base: commit `e7a53d8` no branch `metro-theme-cover-control-centre`.

### R1.1 — Ícones Metro monochrome

Problema: tiles coloridas com PNGs multicoloridos do menu principal; não lê como Metro.
Fazer:
- Substituir os ícones dos tiles do menu principal por glyphs monochrome brancos estilo Metro (pictograma geométrico simples: traço grosso, sem gradiente, sombra ou detalhe fino). Aplicar recolor branco (`#FFFFFF`) sobre a tile colorida; manter tamanho legível no tile.
- Pipeline: SVGs ficam em `sonix-player/assets/icons/`; `sonix-player/tools/svg_to_lvgl.py` gera `src/gui/shell/icons.c`/`icons.h` (lista `ICONS` no script). Adicionar SVGs novos e registrar entradas próprias (nomes novos, não sobrescrever ícones usados em outras telas). Rodar `python3 tools/svg_to_lvgl.py` requer `cairosvg` + `pillow` (VERIFICAR disponibilidade; se pip bloqueado, desenhar os descritores LVGL manualmente ou reutilizar glyph monochrome existente).
- Não alterar ícones de outras telas fora do escopo Metro.

Aceite: `make host -j$(nproc)` exit 0; menu principal com 6 glyphs brancos monochrome sobre tiles coloridas, sem arte multicolorida; dark/light inalterados.

### R1.2 — Quick settings menos cramped, botões menores

Problema: mini-player do control centre apertado; prev/next/play grandes demais.
Fazer em `sonix-player/src/gui/shell/quickpanel.c`:
- Reduzir transporte: play `~56`, prev/next `~48`, repeat/star `~36-40`; gaps `6-8`.
- Coluna info 218 px (R1): título `font_ui_22`; artista `font_ui_22` dim; espaçamento vertical `4-6`.
- Se necessário, capa `176 -> 160 px` e gap `16 -> 12` para folga; capa nunca maior que metade da largura do card.
- Manter: capa async via coverloader, fallback `cover_bg`, guard de clique do transporte, estados hidden/disabled de rádio/estação, refresh no theme.
- Validar card interno 410x294 (R1) e 410x254 (R3PII) sem overflow.

Aceite: `make host -j$(nproc)` exit 0; control centre com música local: capa à esquerda, texto e 3 botões principais à direita sem encostar/cortar; botões menores; troca de faixa atualiza capa; smoke 6 s sem crash.

## Revisão 2 (feedback do usuário)

Base: commit `0fc7675` no branch `metro-theme-cover-control-centre`.

### R2.1 — Ícones de pacote web

Problema: glyphs Metro desenhados à mão não ficaram bons.
Fazer:
- Trocar os 6 ícones do menu principal por glyphs de pacote web consolidado e monochrome, licença compatível com GPL-3.0: **Material Design Icons (Pictogrammers, Apache-2.0)**. Obter SVGs `music`, `play-circle`, `wifi`, `book-open-variant`, `dots-horizontal-circle`, `cog` (24x24 viewBox) de `Templarian/MaterialDesign` (raw GitHub ou npm `@mdi/svg`).
- Salvar em `sonix-player/assets/icons/` mantendo prefixo/nomes `metro-*.svg` ou renomear para `menu-*.svg` (atualizar `ICONS` em `tools/svg_to_lvgl.py:391-396` e `main_menu.c:27-35` se renomear). Regerar `icons.c/.h` com `python3 tools/svg_to_lvgl.py` (cairosvg+pillow já presentes).
- Registrar atribuição/licença: `sonix-player/assets/icons/LICENSE-mdi.txt` ou comentário no `svg_to_lvgl.py`/cabeçalho dos SVGs.
- Manter recolor branco `#FFFFFF` sobre tile colorida; tamanho renderizado ~72–88 px no tile (era o tamanho anterior; manter).

Aceite: `make host -j$(nproc)` exit 0; menu principal com 6 glyphs nítidos Material brancos sobre tiles Metro coloridas; dark/light inalterados; licença registrada.

### R2.2 — Quick settings mais espaçado (de novo)

Problema: mini-player continua cramped; duas fileiras de botões + título/artista comprimem a coluna.
Fazer em `sonix-player/src/gui/shell/quickpanel.c`:
- Transporte em **uma única linha** com 5 botões (repeat, prev, play, next, star) na largura da coluna (~238 px): repeat/star ~32–34, prev/next ~40–44, play ~52, gap ~4–6; remover a segunda fileira `secondary`.
- Aumentar respiro: `NP_INFO_GAP` 8–10, gap entre título/artista/transporte 12–14, `NP_COVER_GAP` 20–24, capa `152–160` px (cabe 254 px de altura interna do R3PII com margem). Centralizar verticalmente a coluna.
- Manter comportamento: hidden/disabled quando rádio/livro, guard de clique, capa async, fallback `cover_bg`, refresh de tema.

Aceite: `make host -j$(nproc)` exit 0; smoke 6 s sem crash; control centre 480x800 e 480x720 sem overflow visível no cálculo (soma alturas <= 254; largura linha transporte <= 238); capa à esquerda, texto e 5 controles à direita com espaçamento visível.

## Revisão 3 — Cover Flow horizontal e gestos do player (configuráveis)

Base: branch `metro-theme-cover-control-centre`, HEAD `0be6489`.

As duas features são viáveis sem dependência nova e sem aumentar a memória do Cover Flow (reaproveita os 6 slots, `face`/`warp` e `coverloader` existentes). Config padrão = desligada, preservando o comportamento atual.

### R3.1 — Orientação do Cover Flow

- Config: `[library] coverflow_horizontal` (0 = vertical, 1 = horizontal), padrão 0; API `coverflow_horizontal()` / `coverflow_set_horizontal(bool)` em `coverflow.c/.h`; setter salva config e re-layouta/repinta se o sheet existir.
- UI: Settings > Music > Library (`musicsettings.c:build_library_page`, perto do toggle `cover_flow`): toggle `coverflow_horizontal` + nota; pode ficar desabilitado/visível só quando `cover_flow` está ligado, mas o valor persiste.
- Implementação em `coverflow.c`:
  - Abstrair eixo: posição/scroll no eixo X quando horizontal (`place_x(d)` no lugar de `place_offset` Y), cartão central fixo em X/Y; laterais recuam para esquerda/direita com escala menor (ex.: 210 -> ~150 px), usando buffers `face`/`warp` existentes; adaptar `slot_turn`, `slot_bind`, `relayout`, `glow` (halo/título centralizados sob o cartão central) e hit test do cartão central.
  - `column_drag_cb`: horizontal commit `adx >= 8 && adx > ady`, `scroll_set(start_scroll - (dx<<16)/CF_STEP_PX)`, fling/snap e tap no cartão central (back card) iguais; vertical drag no top grip fecha o sheet.
  - `edge_drag_cb` (puxar de baixo na grade Música), reutilização de capas/reciclagem de faces, `refresh_theme` e card de trás (lista de faixas) permanecem iguais.
  - Sem buffers novos; 6 slots e ids `COVERLOADER_COVERFLOW_BASE` inalterados. `coverflow_init`/`coverflow_open` continuam iguais.
- Aceite: vertical padrão idêntico; com horizontal, arrastar esquerda/direita, fling e snap trocam álbum; título/glow centrados; tap central abre lista; top grip fecha; capa assíncrona/reciclagem e troca de tema corretas em 480x800 e 480x720; `make host` exit 0 + smoke 6 s.

### R3.2 — Gestos do player (trocar faixa / voltar para a lista)

- Config: `[screen] player_swipe_gestures` (bool, padrão 0); API `player_swipe_gestures()` / `player_swipe_gestures_set(bool)` em `player.c/.h`; persiste em config; toggle + nota em Settings > Music > Now Playing (`musicsettings.c:build_nowplaying_page`). Default desligado preserva: swipe esquerdo na capa abre letras, swipe direito fecha o sheet, puxar da borda superior abre quickpanel.
- Com gestos ligados, na superfície do player (capa/arte/área de info/fundo, excluindo botões de transporte, slider de progresso, área de letras rolável e faixa `panel_edge`):
  - **Swipe esquerda = próxima faixa; direita = faixa anterior**, com commit por distância (~25% da largura ou ~60 px) + velocidade; respeitar disabled/connecting/rádio/livro/podcast usando a mesma lógica de `next_btn_event_cb`/`prev_btn_event_cb`; suprimir CLICKED após arrastar (`player_sheet_drag_active`/flag própria).
  - **Swipe para baixo** fecha o player e volta para `sheet_under` (álbum/artista/playlist/queue/lista de onde abriu), reaproveitando `player_sheet_close(true)`; se simples, animar descida do sheet e restaurar `sheet_under` no fim, mantendo fallback do fechamento existente. Faixa `panel_edge` (topo da arte) continua abrindo quickpanel; swipe para cima não faz nada.
  - Conflitos: com gestos ligados, swipe esquerdo na capa deixa de abrir letras e swipe direito deixa de fechar o sheet (viram prev/next). Manter letras acessíveis: **tap na capa** abre/fecha o painel de letras (mesmo `lyrics_progress_apply`); quando o painel está aberto, swipe horizontal nele continua fechando/abrindo letras? Definir: swipe para baixo fecha o player; swipe horizontal fora do painel troca faixa; botões/letras linha continuam iguais. Documentar no texto da nota da configuração.
  - `sheet_drag_cb` anexado a `cover_panel` (`opening=false`) e `lyrics_drag_cb` no `cover_panel` devem ser ignorados quando `player_swipe_gestures()` está ligado; detector novo no sheet/cover checa alvo e eixo (vertical dominante = fechar; horizontal dominante = troca; thresholds; sem conflito com slider/scroll/controls).
- Aceite: default desligado mantém letras/fechar atuais; ligado: swipe esq/dir troca faixa (botões prev/next continuam, respeitam disabled), swipe baixo retorna à página de origem correta (`sheet_under`), tap na capa abre/fecha letras, panel_edge ainda abre quickpanel, slider/botões/scroll de letras funcionam; persistência após restart; `make host` exit 0 + smoke 6 s sem crash.

### Arquivos e língua

- `src/gui/nowplaying/coverflow.c/.h`, `src/gui/nowplaying/player.c/.h`, `src/gui/settings/musicsettings.c`, `sonix-player/usr/resource/sonix/language/English.ini` (host) e `sonix-packer` INIs tracked correspondentes (chaves `coverflow_horizontal`, `coverflow_horizontal_note`, `player_swipe_gestures`, `player_swipe_gestures_note`); rodar `check-languages.py`.
- Verificação final: `make host -j$(nproc)`, smoke headless (exit 124), `git diff --check`, commits lógicos sem push; não tocar `hiby-sonix-ytm`; deixar untracked existentes intactos.

## Revisão 4 — Cover Flow horizontal com foco ampliado, profundidade 3D e mais sobreposição

Base: branch `metro-theme-cover-control-centre`, HEAD `0031f62`.

Escopo: refinar apenas a apresentação do Cover Flow **horizontal** (`coverflow_horizontal() == true`). O modo vertical padrão continua idêntico (mesmas constantes, buffers e comportamento). Sem configuração nova; o visual horizontal já é a feature opt-in.

### R4.1 — Cartão selecionado maior

- Adicionar constantes só do eixo horizontal em `coverflow.c` (ex.: `CF_H_FOCUS_W 240`, `CF_H_SIDE_NEAR 166`, `CF_H_SIDE_FAR 138`) e usar `place_width(d)` interpolando foco -> lateral -> fundo; `CF_MID_W` (decodificação/face 210) permanece para não aumentar o decode worker.
- Renderizar o cartão central maior (ex. 240 px) a partir da face 210 existente com `scale_face` suavizado (bilinear; hoje é nearest) no buffer `warp` central (cabe: 240x240x2 < 210x210x3). Capas continuam sendo decodificadas uma vez em 210 e recicladas por `faces_rotate`.
- Ajustar `place_offset` horizontal para mais sobreposição: reduzir pitch horizontal (ex.: `CF_H_PITCH_NEAR ~90`, `CF_H_PITCH_FAR ~64`, substituindo `CF_PITCH_NEAR/FAR` quando horizontal) para os cartões laterais tuckearem atrás do foco e uns atrás dos outros. Centralizar glow/título no cartão focado; o hit test do tap central já usa as coords reais de `slots[CF_BEFORE].image`, então acompanha o novo tamanho.
- Ordem Z explícita no horizontal: a cada `relayout`/drag, ordenar os 6 `slot->image` por `|d|` (maior distância atrás, foco na frente; vizinhos em seguida) via `lv_obj_move_foreground`/índice, evitando popping quando um cartão cruza o centro. Manter `sheet`/topbar em frente.

### R4.2 — Efeito leque (fanning) com profundidade e paralaxe

- Nome do visual pedido: **fanning / leque / hand-of-cards** (cartas abertas em leque atrás da carta da frente), diferente do Cover Flow 3D clássico de capas viradas ~70° numa prateleira. O cartão selecionado fica ereto, frontal e maior; os laterais abrem em leque a partir do centro.
- Geometria do leque no horizontal (referência visual `/ / — \ \`, vista de baixo para cima): o cartão central fica no topo/centro do arco (`—`), frontal e maior; os cartões à esquerda inclinam progressivamente como `/` e os à direita como `\`, descendo suavemente em arco (y cresce com `|d|`) e inclinando em perspectiva de baixo para cima (bordas inferiores mais próximas/maiores, topo recuando/escurecendo). Ângulo crescente com `|d|` (ex. 8–12° no vizinho, 16–20° no fundo), espelhado esq/dir; interpolar tudo continuamente com `d` fracionário durante drag/fling, sem timer extra.
- Renderização: warp em leque (rotação + leve perspectiva/afinamento) com alpha antialias e shade crescente no fundo (`CF_FAR_SHADE`), saindo em `RGB565A8`; pode reutilizar/estender `warp_square` para rotação em plano + trapezóide. O cartão central permanece frontal, nítido e sem warp (só escala maior via `scale_face`).
- Paralaxe: durante o scroll, cartões em tiers de profundidade diferentes (foco, vizinho, fundo) deslizam/giram em velocidades angulares e offsets verticais ligeiramente diferentes, derivados de `d` (sem camadas extras); o fundo também pode ficar um pouco mais escuro/menor para separar planos. O empilhamento (z-order) por `|d|` faz os cartões se sobreporem como leque.
- Memória: buffers continuam efêmeros (`big_alloc`/`buffers_free` no `sheet_park`). Se o alpha 3D exigir mais linhas nos slots externos que os atuais `warp_max_h=90`, aumentar a alocação horizontal só enquanto o sheet está aberto (esperado +~0,2–0,5 MB no pico; vertical inalterado). Não criar buffers persistentes nem mudar ids do `coverloader`.
- Manter gestos e estados existentes no horizontal: drag commit `adx>=8 && adx>ady`, fling/snap (`CF_STEP_PX` pode ser recalibrado ao novo pitch), tap no cartão central abre o back card/track list, top grip fecha, `refresh_theme`, cover assíncrono/reciclagem, glow/título.

### Aceite R4

- Vertical padrão bit-a-bit igual em geometria/comportamento; horizontal: foco visivelmente maior (~240 px), laterais menores com perspectiva/sombra/antialias e mais sobrepostos, z-order estável durante drag/fling; sem clipping fora do viewport; cartões laterais não cobrem o central.
- Tap central, back card, top grip, tema, troca de capa assíncrona e drag/fling funcionam em 480x800 e 480x720; toggle horizontal persiste; `make host -j$(nproc)` exit 0 sem warnings; smoke headless exit 124; `git diff --check`; medir/relatar memória extra alocada no sheet.
- Arquivos: `sonix-player/src/gui/nowplaying/coverflow.c` (e `.h` só se necessário). Sem push; não tocar `hiby-sonix-ytm`; manter untracked existentes; commits lógicos na branch atual.

## Revisão 5 — Cover Flow clássico + performance, animação na troca de capa e contraste da cor dinâmica

Base: branch `metro-theme-cover-control-centre`, HEAD `41da30b7`.

### R5.1 — Corrigir Cover Flow horizontal para Cover Flow clássico (iTunes/iPod/Finder) e performance

Substitui R4.2 (leque/fanning), mantendo de R4.1 o foco maior e a sobreposição. Escopo só horizontal; vertical intacto.

- **Geometria:** cartões laterais são planos verticais girados **somente em torno do eixo Y** (vertical); **sem rotação em Z** (sem inclinação/roll `/` `\`) e **sem arco vertical** (`CF_H_ARC_*` removido). Cartões ficam alinhados verticalmente com o centro (mesmo `mid_y`), bordas verticais permanecem verticais; perspectiva clássica: lado próximo (voltado ao centro) mais alto, lado distante mais baixo/estreito e escurecido (`CF_FAR_SHADE`), topo/base convergindo horizontalmente (trapezóide com bordas laterais verticais), espelhado esquerda/direita. Central frontal, maior (~240), sem warp; laterais ~166/138, pitch ~90/64, z-order por `|d|`. Ângulo Y crescente com `|d|` (ex.: 45–65° no vizinho, até ~75° no fundo, estilo Cover Flow).
- **Performance (drag fluido no device MIPS):**
  - Reescrever o warp horizontal sem divisões por pixel/64-bit no loop: usar projeção Y-axis em ponto fixo, passos incrementais por linha/coluna, alfa de borda e amostragem nearest/bilinear só onde necessário; sem tabelas/buffers persistentes novos.
  - Geometria lateral constante/normalizada para `|d| >= 1` (tiers: vizinho/fundo com tamanho/ângulo fixos ou quantizados) e cache por slot; só os slots que cruzam a região central (no máximo 2) mudam de geometria por frame; quantizar atualização do warp (ex.: passos de 2–4 px/ângulo) para não rewarp todos os 5 slots a cada pixel de drag.
  - Cachear ordem Z: calcular ordem desejada por `|d|` e só chamar `lv_obj_move_foreground`/índice quando mudar; evitar invalidar/redesenhar tela inteira a cada frame; invalidar só os slots alterados.
  - Corrigir notas do reviewer: margem de segurança de 2–4 px no bbox de preview/warp (não cortar borda), e `warps_resize` verificar falha de `big_alloc` sem deixar ponteiro inválido/overflow.
  - Manter memória efêmera (~0,3 MiB no sheet aberto), liberada em `sheet_park`; vertical sem delta.
- **Aceite:** visual clássico (sem roll Z/arco), foco maior, laterais girados em Y com perspectiva e mais sobrepostos; drag/fling/snap/tap central/top grip/tema/capa assíncrona funcionando; em host sem stutter evidente; no device MIPS redução clara de custo por frame (sem divisão no loop por pixel, no máx. 2 slots rewarpados por frame, ordem Z só move quando muda); `make host` exit 0 sem warnings; smoke 6 s exit 124; geometria e z-order verificados via GDB; commits lógicos sem push.

### R5.2 — Animação da capa na troca por gesto

- **Escopo:** nos gestos horizontais do player (`player_swipe_gestures()` ligado) que trocam de faixa (`player_swipe_step` em `player.c`), e opcionalmente botões prev/next usando o mesmo helper; não muda comportamento quando gestos desligados.
- **Durante o arraste:** antes do commit, mover a capa (`cover_img` / camada visual da arte) acompanhando o dedo em X com resistência (ex.: `translate_x = dx * 0.35`, limitado a ~±60 px); abaixo do threshold volta ao lugar com animação curta (~150 ms ease-out). Somente translação horizontal: sem vertical, sem escala, sem fade/opacidade. Não mover `cover_panel` inteiro (letras/panel_edge ficam parados); não capturar botões/slider/letras.
- **No commit:** slide horizontal convencional puro — capa atual desliza para fora no sentido do swipe (~150–200 ms, somente `style_translate_x` para `-dir * OUT_PX`) enquanto a faixa troca; quando a nova capa chega em `apply_cover_result()`, ela entra do lado oposto (~180–220 ms, somente translate X `dir * IN_PX` → 0, ease-out) para dar sensação de continuidade. Sem capa (rádio/podcast/arquivo sem arte), o placeholder também só desliza em X na entrada, sem fade.
- **Robustez:** cancelar animação anterior e resetar somente `translate_x` em swipe rápido consecutivo; usar epoch/contador de faixa para não animar capa antiga atrasada; funciona em Standard/Alternative/Waveform/Metro/Studio (se Studio tiver arte própria, animar a dele também); sem assets ou RAM extra.
- **Aceite:** arrastar mostra movimento e snap; soltar dispara slide out/in sincronizado com a troca; swipe rápido/duplo não deixa capa deslocada ou antiga; sem crash com/sem arte; `make host` + smoke; verificar posição X via GDB/eventos; commits lógicos sem push.

### R5.3 — Contraste e vivacidade da cor dinâmica (cover accent / highlight)

- **Problema:** `cover_page_accent()` (`cover.c:1150-1250`) só limita luma 90–190 (0..255) e não garante contraste WCAG nem saturação mínima; capas escuras/apagadas geram acento quase preto/cinza com pouco contraste contra fundo escuro/preto e contra branco.
- **Algoritmo:** após escolher a família de cor dominante:
  - usar luminância relativa sRGB linear (`0.2126R + 0.7152G + 0.0722B`) e contraste WCAG em vez de luma aproximada;
  - garantir saturação/croma mínima (ex.: HSV S >= ~0.55 ou elevar croma mantendo hue; se a capa for realmente sem cor, fallback ao accent do tema); evitar cores "apagadas";
  - normalizar a luminância para banda utilizável que contraste tanto com preto quanto com branco/superfícies do tema: alvo perto do ponto de máximo contraste mútuo (L relativa ~0.18–0.24; piso ~0.12, teto ~0.35), ajustando lightness preservando hue; escolher cor de ícone/texto sobre o acento (preto ou branco) pela maior razão de contraste; assegurar >=3:1 para ícones/controles contra fundo e >=4.5:1 quando usado como texto, nos temas dark/light/Metro;
  - aplicar o helper final shared a todos os caminhos de cor dinâmica: override de `theme.c`, `chrome_accent`/Metro slider, `album_tone`/`alt_mark`, quickpanel e highlight do sistema (não só a um deles);
  - invalidar/recomputar acentos derivados em cache (`cover_colours` / epoch) para não manter cores antigas escuras.
- **Aceite:** capas escuras, cinzentas ou dessaturadas geram acento vivo e legível (razões de contraste verificadas por script/teste ou GDB para preto/branco/fundo do tema); capas acinzentadas caem no accent padrão; cache atualizado; `make host` + smoke; sem warnings; commits lógicos sem push.
- Arquivos previstos: `src/gui/nowplaying/coverflow.c`, `src/gui/nowplaying/player.c/.h`, `src/gui/nowplaying/cover.c/.h`, `src/gui/shell/theme.c/.h`, `src/gui/shell/quickpanel.c`, possivelmente `musicsettings.c` só se nota; verificar `check-languages.py` se tocar INIs.


### R5.4 — Localização das strings novas (i18n)

- **Problema:** as chaves novas de R3 (`coverflow_horizontal`, `coverflow_horizontal_note`, `player_swipe_gestures`, `player_swipe_gestures_note`) foram inseridas com texto em inglês em todos os 14 INIs de idioma, nas duas árvores (`sonix-packer/assets/R1` e `R3PII`, 28 arquivos), inclusive `Português BR.ini`. `musicsettings_cover_accent_note` também ficou desatualizada após o acento da capa virar override global (fala só de Standard/Alternative).
- **Fazer:**
  - Traduzir naturalmente as 4 chaves novas para os 14 idiomas (Inglês, Português BR, Čeština, Deutsch, Español, Français, Italiano, Nederlands, Norsk, Polski, Russian, Ukrainian, Japanese, Chinese), mantendo terminologia/estilo já usados em cada INI; preservar nomes de marca (`Cover Flow`, `Metro`) e formato `chave = valor`, ordem/posição das chaves.
  - Atualizar `musicsettings_cover_accent_note` no English.ini para refletir o comportamento atual e traduzir nos demais 13 idiomas (nota concisa, cabe na UI).
  - Manter consistência entre as árvores R1 e R3PII (mesmas chaves/traduções; ajustar só se houver diferença de dispositivo).
  - Espelhar os 14 INIs atualizados nas cópias untracked do host `sonix-player/usr/resource/sonix/language/*.ini` (exceção permitida; não tocar outros untracked).
- **Aceite:** `check-languages.py` OK; nenhum INI não-inglês contém os placeholders ingleses dessas chaves; strings localizadas carregam ao trocar idioma (verificar por GDB/arquivo/config ou rodando com INI correspondente); `make host` exit 0; smoke 6 s exit 124; commit só dos INIs tracked na branch atual, sem push.


### R5.5 — Intensidade de escurecimento do fundo do player

- **Status:** implementado em 2026-12-16 (commits 7abceea, e6019a7).
- **Objetivo:** opção configurável para controlar quanto o background borrado do Now Playing é escurecido (dark) ou clareado (light) em relação à capa do álbum.
- **Estado atual:** `src/gui/nowplaying/cover.c` define `BACKDROP_BRIGHTNESS_PCT 42` (linhas ~36-38) e aplica `rgb * 42/100` no dark ou `255 - (255-rgb)*42/100` no light no blur do backdrop (`make_backdrop` e caminho do lyrics/backdrop).
- **Proposta:** config `[ui] player_backdrop_dim` em % (0..100, default 42 preservando o visual atual); API `cover_set_backdrop_dim(int pct)` ou similar em `cover.c/.h`, salvar config e recarregar/rebuildar backdrop quando mudar (invalidar cache/reload do player; aplicar próximo backdrop conforme comentário existente de `cover_set_backdrop_light`).
- **UI:** controle (slider/pills) em Settings > Music > Now Playing (`musicsettings.c:build_nowplaying_page`) + nota; refletir no preview/repaint do player; Metro não usa backdrop borrado (sem efeito visível até existir backdrop), manter comportamento.
- **i18n:** novas chaves nos 14 idiomas (28 INIs tracked em `sonix-packer/assets/{R1,R3PII}/usr/resource/sonix/language/*.ini` + mirror host untracked), rodar `check-languages.py`.
- **Arquivos previstos:** `cover.c/.h`, `player.c/.h`, `musicsettings.c`, INIs; verificação `make host -j$(nproc)`, smoke headless exit 124, `git diff --check`.

## Revisão 6 — Emulador de Game Boy Advance: viabilidade e plano

Status: pesquisa/plano somente; nenhum código GBA criado ainda. Base: `src/gb` (Gearboy: GB/GBC), branch `metro-theme-cover-control-centre`.

### Viabilidade de hardware

Fatos verificados:
- Alvo: HiBy R1, Ingenic X1600E. CPU principal XBurst1 MIPS32r2 little-endian (o32, FPU, sem DSP/GPU 3D), 1.0–1.1 GHz (kernel recente reporta 1104 MHz / 1099 BogoMIPS; frequência real no Linux 4.4 da HiBy: VERIFICAR com `cat /sys/devices/system/cpu/cpu0/cpufreq/*` no device), 16 KB L1I + 16 KB L1D + 128 KB L2. Núcleo secundário XBurst0 240 MHz existe no SoC; uso pelo Linux/Sonix: VERIFICAR (assumir 1 core).
- RAM: 64 MB SIP DDR2/LPDDR2 compartilhada com Linux + UI Sonix. Sem swap confiável no R1; alocação precisa ser efêmera e medida (RSS).
- Saída: painel RGB565 480x800 (R1) / 480x720 (R3 Pro II), touch multitoque via evdev, áudio PCM 44.1/48 kHz via ALSA (DAC), microSD.
- Emulador existente GB/GBC: Gearboy C++ (GPL-3.0-or-later), thread única de emulação, PCM bloqueante de 46 ms como metrônomo, 2 buffers de 160x144 e upscale 3x para 480x432 na thread de UI; compila C++ com `-O3` em hot paths, `-static-libstdc++ -static-libgcc`, `glibc_compat.h`, código do player travado em RAM (`lock_code_pages` em `main.c`) e `check-abi`.

Requisitos GBA: ARM7TDMI ARMv4T + Thumb a 16.78 MHz, 240x160 RGB555 59.73 Hz, PPU com modes 0–5 (incl. affine), DMA, timers, 4 canais de áudio PCM/8-bit a 32.768 kHz, 32 KB IWRAM + 256 KB EWRAM + 96 KB VRAM + 1 KB palette + 1 KB OAM, ROM 8–32 MB, saves SRAM/Flash/EEPROM, BIOS (usar HLE; BIOS original do usuário é opcional e nunca vai no repo).

Conclusão: **viável com condições**:
- Interpretador puro provavelmente NÃO sustenta 59.7 fps em GBA no X1600 junto com UI/áudio. É obrigatório **dynamic recompiler (dynarec) MIPS32r2** para ARM+Thumb (tradução de blocos para código MIPS nativo), ou aceitar interpretador lento só como protótipo.
- **Direção escolhida (premissa): core gpSP** (fork libretro de notaz/davidgfnet) com `-march=mips32r2` e dynarec habilitado, considerados suficientes como caminho principal. O gpSP tem dynarec para MIPS 32/64, little/big-endian, e roda em PSP (MIPS32 333 MHz) e OpenDingux; o core é pensado para aparelhos portáteis. O X1600 a ~1 GHz com 128 KB L2 tem margem de CPU bem maior que um PSP, mas a memória (64 MB total) e o cache pequeno são os riscos reais — validados na prática no G0.
- Memória é o gate mais apertado: ROM até 32 MB + cache dynarec + framebuffers/estado + player Sonix. Meta inicial: pico do modo GBA <= ~24 MB adicionais com ROM típica <=16 MB; ROM 32 MB pode exigir mmap read-only/page cache ou ser limitada/avisada. Medir `MemAvailable`/RSS no R1 antes de integrar UI. `VERIFICAR` no device.
- Escrita de código gerado exige `mmap(PROT_READ|WRITE|EXEC)` + flush de cache de instrução MIPS (`cacheflush` syscall / `__builtin___clear_cache`); compatibilidade com kernel 4.4.94/W^X e glibc 2.22: `VERIFICAR` no primeiro spike. Endianness/ABI o32 e restrição de registradores do dynarec MIPS do gpSP: `VERIFICAR`.
- Áudio GBA 32.768 kHz precisa resampling para 44.1/48 kHz e sync com PCM bloqueante; orçamento de CPU do PPU/áudio soma ao dynarec.
- Licença: gpSP é GPL (verificar se GPL-2.0-only ou "or later" nos headers; GPL-2.0-only é incompatível com o player GPL-3.0). mGBA (MPL-2.0, interpretador C sem dynarec) fica apenas como referência/fallback se houver bloqueio de licença/portabilidade do gpSP; VBA-M (GPL-2.0) só como alternativa de referência. Só integrar core com licença compatível e manter core isolado em `src/gba/` com LICENSE próprio; não misturar com `src/gb/` (evitar colisão de símbolos/miniz e preservar GB/GBC bit-a-bit).

### Fases (gates antes de investir na UI)

- **G0 — Validação prática de performance/memória do caminho principal gpSP (`-march=mips32r2`, dynarec habilitado) no host + target (1–2 dias):** importar core gpSP sem libretro/RetroArch (apenas CPU/PPU/APU/memória/dynarec), compilar para host e para MIPS (`make target`, `-O3`, `-march=mips32r2`, `-fno-exceptions -fno-rtti`, `-static-libstdc++ -static-libgcc`, `glibc_compat.h`). Rodar ROMs de teste/homebrew e medir ms por frame, cache de tradução, RSS/virtual, flush de cache. **Gate:** >= ~55–60 fps em ao menos 2 ROMs representativas no R1 (ou decidir claramente se aceita frameskip/overclock/30 fps); se dynarec MIPS não funcionar no Linux 4.4, parar e reavaliar (mGBA apenas como referência/fallback ou projeto inviável).
- **G1 — Facade e runtime (`src/system/gba`):** `gba_core.h/.cpp` (gate C++ como `gbcore`), thread de emulação, buffers duplos 240x160, áudio PCM/ALSA com resample, saves (SRAM/Flash/EEPROM + save state slot único), pausa/stop e limpeza de memória no quit. Reaproveitar arquitetura de `gearboy.c` (sequência de frames, áudio como metrônomo, `select`/`start` etc.). **Gate:** boot/play/save/savestate em 5 ROMs; sem crash/leak ao abrir/fechar repetidamente; pico de memória medido no R1.
- **G2 — UI e input (`src/gui/gba`):** lista de ROMs em microSD (`.gba`; nome do header/DB), tela de jogo com upscale inteiro 2x (240x160 -> 480x320, cabe em 480x800/480x720) ou 2x com shader opcional, controles touch com D-pad + A/B + L/R + Start/Select multifinger (`gbinput.c` como base; até 5 contatos), menu in-game (savestate/loadstate/quit/settings), preencher entrada "GBA" em Other/Gearboy ou página própria; strings i18n nos 14 idiomas e ambas árvores. **Gate:** jogar com toque sem conflitos; layout ok nas duas resoluções; UI não bloqueia thread de emulação.
- **G3 — Robustez/perf e acabamento:** perfis de optimização por objeto, tamanho do dynarec cache, quantização/limites de frameskip, mapeamento de saves por CRC/header, RTC opcional (VERIFICAR jogos que usam), BIOS HLE completude (VERIFICAR com testes de jogos que dependem de BIOS), pause ao abrir quickpanel/overlay, térmica/bateria; opcionalmente fast-forward sem som (só se CPU permitir). Sem link cable/Bluetooth multiplayer.
- **G4 — Device e empacotamento:** cross build completo, `check-abi`, instalador `r1.upt`/pack, teste no R1 real com 30 min de jogo, áudio sem underrun sustentado, queda de bateria/temperatura; fallback: se G0/G4 falhar, feature fica atrás de flag/removida sem afetar GB/GBC.

### Memória e integração

- Não carregar ROM em cópia duplicada; preferir uma cópia única/mmap read-only com leitura sob demanda; cache dynarec configurável (começar ~4–8 MB; medir hit rate).
- Liberar/fechar caches de capa/música e parar playback antes de iniciar GBA; manter buffers do emulador efêmeros (`big_alloc`/free no stop), como Gearboy faz.
- C++ extra: não adicionar exceções/RTTI; cuidado com `new`/STL pesado; usar `-ffunction-sections -fdata-sections --gc-sections`; medir tamanho de binário (código travado em RAM).
- UI/idioma: novas chaves `gba`, `gba_empty_note`, `gba_start_failed`, etc.; `check-languages.py`; nunca incluir ROMs/BIOS de terceiros no repo; testes usam homebrew de licença livre ou arquivos locais do usuário.
- Arquivos previstos: `src/gba/` (core upstream + LICENSE + README), `src/gba/gbacore.h/.cpp`, `src/system/gba/{gba.c,gbainput.c,gbadb.c}`, `src/gui/gba/{gbapage.c,gbaplay.c,gbasettings.c}` (ou extensão controlada de `gearboy/`), `Makefile`, INIs, docs README/FEATURES/PATCHES.

### Pendências VERIFICAR (bloqueiam G0/G1)

- Frequência real/afinidade dos cores X1600 no kernel HiBy 4.4.94 e se o XBurst0 está disponível; desempenho real de MIPS32r2 sem FPU nos hot loops.
- Suporte do gpSP dynarec MIPS a MIPS32r2 little-endian o32 no GCC 9/Rockbox toolchain; instruções privilegiadas/PSP-specific; `cacheflush`/mmap executável no kernel 4.4; tamanho mínimo de cache e invalidação.
- RAM livre real no R1 com Sonix rodando (player/UI/caches), pico RSS com ROM 16/32 MB, comportamento do zram/compaction; se 32 MB ROM é viável ou precisa limite.
- Latência/underrun de áudio GBA (32.768k -> 44.1k) com PCM 46 ms no R1; custo do PPU software (affine/mosaic) e do upscale 2x na thread UI.
- Licença exata do gpSP escolhido (GPL-2.0-only vs +) e compatibilidade com GPL-3.0 do player; alternativa mGBA/MPL-2.0 se necessário.
- Suporte a saves Flash/EEPROM/RTC e BIOS HLE nos jogos alvo; mapeamento de controles touch (D-pad+A/B+L/R+Start/Select) em 480x800/480x720.
- Existência de R1 físico para rodar G0/G4; sem device, somente host/cross build e benchmark indicativo (não prova viabilidade).

## Revisão 7 (etapa futura) — Sleep no Now Playing e atalhos para artista/álbum

**Status:** planejado; **não iniciar** antes de concluir a etapa atual do worktree GBA (unificação do menu/tile GB/GBC/GBA, página de configurações e menu in-game). Sem código nesta revisão.

### Objetivo

- Adicionar no menu do Now Playing uma função **Sleep** para interromper a reprodução de música após N minutos/horas configuráveis, visível e cancelável rapidamente.
- Adicionar acesso rápido, a partir do Now Playing, à página do artista e do álbum da faixa atual. O overflow "..." já oferece **Show album** (`show_album`/`open_album_cb` em `trackmenu.c:1729-1807`) para faixas locais/Qobuz/Tidal e **Show podcast** para episódios; **falta o item para o artista**. Preservar o álbum existente e completar o artista (mais atalho direto opcional nos labels, se couber sem conflito).

### Sleep no menu Now Playing

- **Reutilizar o motor existente**, não criar timer paralelo: `src/system/playback/sleeptimer.c/.h`, perfil `SLEEPTIMER_MUSIC` (`[player] sleep_timer` / `sleep_minutes`, 0..23h59). O timer já é compartilhado por Settings ▸ Music e quickpanel; alterações precisam refletir e permanecer sincronizadas nesses lugares.
- **Entrada no menu:** adicionar item "Sleep" no popover do Now Playing (`src/gui/nowplaying/trackmenu.c`, função `trackmenu_open`; cuidado com tabela `ITEMS[]` estática para o extrator de strings `LABEL_STRUCTS`). Exibir estado atual: desligado, ou tempo restante/"Sleep in X min" quando armado.
- **Seletor:** abrir controle de duração no próprio contexto do menu (página/popover compacto) com Off e ajuste de horas/minutos arbitrário até 23:59 (preferir reutilizar `settingsrow_toggle_duration`/`settingsrow_duration` como em `musicsettings.c:1789-1809`; se o widget não couber no popover, usar página modal pequena acima do player, sem perder o retorno ao player/fila). Escritas via `sleeptimer_set_enabled(SLEEPTIMER_MUSIC, ...)` / `sleeptimer_set_minutes(SLEEPTIMER_MUSIC, ...)`; ligar com duração > 0 deve passar a contar imediatamente se já houver música tocando (conferir semântica de `sleeptimer_note_playing`; não exigir pausar/tocar de novo). Desligar ou zerar cancela e persiste.
- **Expiração:** continua sendo o callback existente (`sleep_timer_cb` em `player.c`/`sleeptimer_expired`) que para a reprodução; validar que o menu/remaining não mostram valor obsoleto após expirar ou após alteração pelo quickpanel/Settings.
- **Escopo:** somente música (cartão, Tidal, Qobuz; mesmo conjunto do timer MUSIC). Rádio, podcasts/audiolivros, GB/GBA e Bluetooth receiver não ganham timer por esta entrada; podcasts/audiolivros mantêm seus timers próprios. Não bloquear o sleep quando um overlay abrir/fechar.

### Atalhos para artista/álbum a partir do Now Playing

- **Menu Now Playing:** adicionar o item ausente "Go to artist" (chave i18n nova, ex. `show_artist` ou `trackmenu_show_artist`) ao popover `trackmenu_open` (`trackmenu.c:ITEMS[]`), mantendo o "Show album" (`show_album`/`open_album_cb`) já existente e o "Show podcast" para podcast. Ocultar ou desabilitar com aviso quando artista/álbum não existirem (rádio, podcast para artista, metadados ausentes). Não duplicar o item de álbum nem alterar o rótulo/comportamento atual de "Show album".
- **Entrada direta opcional:** tornar os textos de artista/álbum exibidos no Now Playing tocáveis para abrir a página correspondente, com área de toque confortável e sem conflito com gestos existentes (swipe de faixa/fechar player, toque na capa para letras, `panel_edge`, slider, botões). Onde o layout não mostrar artista/álbum (Standard/Alternative/Waveform/Metro/Studio), o acesso fica garantido pelo item no overflow.
- **Resolução/navegação do álbum:** reaproveitar `open_album_cb` (`trackmenu.c:1729-1807`) para local, Qobuz, Tidal e podcast, mantendo `player_sheet_close(false)` + `switcher_set_player_return(...)`; voltar deve retornar ao player sem perder fila/posição/playback.
- **Resolução/navegação do artista:** obter nome do artista pelos metadados/banco da faixa atual; para biblioteca local abrir `medialist_open_artist(name)` (`medialist.c:3116`). Para faixas Qobuz/Tidal, **VERIFICAR** se existem `qobuzpage`/`tidalpage` de artista; se não existirem, manter o atalho oculto/desabilitado nesses casos sem quebrar. Não abrir artista por nome aproximado em serviço de streaming sem id próprio.
- **Sem regressão:** navegação deve funcionar em todos os layouts e tamanhos (R1 480x800, R3PII 480x720) e depois do retorno da página; não alterar comportamento de `sheet_under`, gestos ou animações do player.

### Plano de implementação (fases pequenas)

1. **Sleep:** item + seletor no menu Now Playing reutilizando `sleeptimer`; leitura/escrita/refresh sincronizado com Settings e quickpanel; strings i18n (14 idiomas × R1/R3PII + mirror host); teste de armar, alterar, cancelar, expirar e persistir.
2. **Atalhos:** helpers de resolução de artista/álbum da faixa atual; labels tocáveis + itens no `trackmenu`; integração de navegação/volta ao player para local e streaming; fallback/ocultação sem metadados.
3. **Acabamento/verificação:** revisar layouts Standard/Alternative/Waveform/Metro/Studio, foco/área de toque, textos longos/ellipsis; `check-languages.py`; build/smoke/GDB.

### Critérios de aceite

- [ ] No menu Now Playing, Sleep permite escolher Off ou qualquer duração (minutos/horas) e reflete o estado do timer de música já existente; quickpanel e Settings ▸ Music mostram o mesmo estado.
- [ ] Com música tocando, armar N minutos conta imediatamente; ao expirar, a reprodução para pelo caminho existente; cancelar/zerar desarma e persiste em `[player] sleep_timer`/`sleep_minutes`.
- [ ] O item "Go to artist" no overflow "..." do Now Playing abre a página do artista; "Show album" existente continua abrindo a página correta do álbum; voltar retorna ao player com fila e reprodução preservadas. Atalho direto nos labels, se implementado, faz o mesmo.
- [ ] Metadados ausentes ou fonte sem página de artista desabilitam/ocultam o atalho com segurança (sem crash/popup de erro ao tocar).
- [ ] `make host -j$(nproc)` exit 0 sem warnings novos; smoke headless `SDL_VIDEODRIVER=dummy SONIX_NO_MOUNT=1 SONIX_NO_SYSSERVER=1 SONIX_SD_ROOT=/tmp/opencode/sonix-sd timeout 6 ./sonix_player_host` exit 124; `python3 tools/check-languages.py` OK nos dois devices; `git diff --check` limpo.
- [ ] Sem segredos/ROMs/BIOS/saves no repo; commits no branch atual sem push; não tocar `/home/lucas/Projetos/hiby-sonix-ytm`.

### Pendências VERIFICAR

- Semântica exata de `sleeptimer_set_enabled/set_minutes` enquanto já está tocando e sincronização com quickpanel/Settings (`sleep_refresh`, `playback_loaded_cb`).
- API existente de página de artista em Qobuz/Tidal (ou ausência dela) e como o `switcher`/`medialist` devolve do artista/álbum para o player.
- Quais layouts exibem labels separados de artista/álbum e se tocar nesses labels conflita com gestos/scroll/edição existente.
- Strings `sleep_timer`/`show_album` já existentes nos 14 INIs e novos textos necessários (menu, estado restante, ir para artista); extrator de strings do popover (`LABEL_STRUCTS`).

## Revisão 8 (etapa futura) — Screensaver de grade de capas com animação 3D/pan

**Status:** planejado; **não iniciar** antes de concluir a etapa atual do worktree GBA/i18n. Sem código nesta revisão. Inspiração visual: tiles dinâmicos da tela inicial do Windows Phone / capas de iTunes; visualização própria.

### Objetivo e comportamento

- Novo screensaver **opcional e ligável/desligável** ("Grade de capas") que exibe um grid de capas de álbuns da biblioteca:
  - **Grade configurável em largura** (ex.: 2/3/4/5 colunas; largura da célula derivada da largura útil); altura da célula proporcional (quadrada, como capa de álbum) e número de linhas derivado da tela; grade com margem maior que o viewport para permitir pan sem bordas vazias.
  - **Capas mudam lentamente**: cada tile troca de capa periodicamente com **giro 3D aleatório** (eixo X ou Y, ângulo 0–180° visual, sombra/escurecimento ao virar), com pausas e durações aleatórias; troca a capa no ponto de 90° para esconder o corte (frente/verso podem usar a mesma capa ou verso neutro escuro).
  - **Pan lento e aleatório do grid inteiro** para esquerda/direita/cima/baixo, com velocidade suave e mudanças de direção aleatórias, wrap-around contínuo sem saltos visíveis; sem blanks nas bordas.
  - Visual "3D" deve ser **pseudo-3D barato** (transformação/scale/skew/imagem LVGL, backface/escurecimento), não malha 3D por pixel no MIPS X1600 sem GPU; medir FPS/CPU no host e `VERIFICAR` no R1. Alvo inicial ~12–20 fps (`lv_timer` 50–80 ms), atualizar apenas tiles visíveis/áreas sujas; se pesado, baixar FPS ou colunas.
- **Ativação/configuração:**
  - Config bool nova em `[screen]` (ex.: `screensaver_covers`, **default ligado** = opção habilitada; usuário pode desligar em Settings ▸ Display). Option `screensaver_covers_cols` (ex.: default 3; faixa 2–5, clamp).
  - **Só exibir quando o carregador estiver conectado e o aparelho estiver em uso/tela acesa** (nunca em bateria). Proposta: após período de inatividade com tela ligada no carregador; toque/qualquer tecla/swipe dispensa e volta à tela anterior; ao desconectar o carregador esconder imediatamente; não pode substituir o caminho existente do screensaver de wake (`[screen] screensaver`) nem mexer no sleep/standby/timeout de tela. Interpretação exata do gatilho "enquanto em uso" e timeout: **VERIFICAR** com o usuário/`power`; default seguro = só com carregador conectado e tela acesa, sem exibir em bateria e sem impedir apagar tela/standby.
  - Não interromper reprodução de música, GBA/GB, gravações, sleep timer; pausar/esconder o overlay quando quickpanel, menus/modais, player bloqueante ou tela de bloqueio estiverem na frente, e retomar/avaliar condição ao voltar.
- **Capas:** listar álbuns/capas da biblioteca local assincronamente (DB/cache existentes), reaproveitar `coverloader`/thumbnails em tamanho de tile (ex.: 128–192 px) sem decodificar na thread GUI; pool limitado de tiles reciclados e cache LRU pequeno; falha/sem capa usa placeholder ou pula álbum; ordem aleatória enviesada para não repetir a mesma capa; memória adicional pequena e liberada ao sair (`VERIFICAR` APIs exatas de enumeração de capas e alocação no R1).

### Arquitetura proposta

- Novo módulo isolado `src/gui/settings/screensavergrid.c/.h` (ou equivalente) com overlay em `lv_layer_top`, timer próprio e RNG com seed determinístico para testes (`config`/hook de debug apenas, não UI); não misturar com o render atual do `screensaver.c` além do ponto de gatilho/ocultação. Reaproveitar `power`/charger detect (`VERIFICAR` API pública `power_charging_*`/bateria; distinguir "conectado ao carregador" de "carregando" e limite de carga) e infra de `coverloader`.
- Estado: lista de álbuns/capas, pool de `N = colunas*linhas + margem` tiles, offsets fracionários de pan (loop), por tile: capa atual/próxima, fase (pausa/giro), eixo, ângulo, duração; scheduler aleatório com limites para não atualizar todos os tiles ao mesmo tempo. Pan: posição em `int32` subpixel/px com acumulador de velocidade e wrap; sem realloc por frame.
- Geometria: `cols` configurável, `tile = lv_obj`/canvas quadrado; halo/sombra leve; layout recalcula em rotação/resolução (portrait 480x800, R3 480x720; paisagem apenas se suportada e sem conflito com GBA/player; caso contrário, restringir ao retrato).
- Integração UI: Settings ▸ Display (`src/gui/settings/settings.c`, junto ao bloco `screensaver` existente) com toggle `screensaver_covers` + pills de largura/colunas; refletir em `screensaver_refresh`/`theme_register_refresh`; strings novas nos 14 idiomas × R1/R3PII (28 INIs tracked) + mirror host `sonix-player/usr/resource/sonix/language/*.ini`; `python3 tools/check-languages.py`.

### Plano de implementação (fases pequenas)

1. **Contrato/config/UI + mock:** config `[screen] screensaver_covers` (default 1), `screensaver_covers_cols` (default 3), UI Settings ▸ Display com toggle/pills, i18n; detecção de carregador/condição de ativação encapsulada e testável via GDB/hook.
2. **Overlay grid estático:** overlay fullscreen no layer top, pool de tiles, origem assíncrona de capas via `coverloader`/DB, layout por colunas/tamanho, placeholder e liberação completa; validar nas duas resoluções e com 0/1/centenas de álbuns.
3. **Animações:** pan lento aleatório com wrap (RNG seed); flip pseudo-3D aleatório por tile com pausas; coordenação pan/flip/FPS; medir frames, CPU e memória no host; reduzir carga se necessário.
4. **Gatilhos e integração:** mostrar só com carregador conectado + tela em uso/idle conforme decisão; dispensar com toque/tecla; sair ao desconectar; pausar/ocultar sob overlays; não regredir screensaver existente Album/Images, power/standby, player, GBA.
5. **Verificação:** build/smoke, harness determinístico (geometria, bounds, pan wrap, RNG), GDB charger on/off e dismiss, i18n, diff check; documentar medições e pendências R1.

### Critérios de aceite

- [ ] Opção "Grade de capas" em Settings ▸ Display persiste default ligada e pode ser desligada; largura em colunas configurável (2–5, clamp) e aplicada ao vivo; textos nos 14 idiomas.
- [ ] Quando habilitado e com carregador conectado em uso, o overlay aparece com grid quadrado de capas; em bateria ou com carregador desconectado nunca aparece; toque/tecla dispensa e volta à tela anterior.
- [ ] Capas carregam assíncronas da biblioteca, trocam lentamente com flip pseudo-3D aleatório e o grid todo faz pan lento aleatório contínuo sem saltos/bordas vazias; RNG reproduzível em teste.
- [ ] Sem crash/leak ao abrir/fechar repetidamente; sem regressão dos screensavers existentes (`Album`/`Images`), wake/standby, player/quickpanel, GB/GBC/GBA; não decodifica capa na thread GUI nem aloca por frame.
- [ ] `make host -j$(nproc)` exit 0 sem warnings novos; smoke headless exit 124; `python3 tools/check-languages.py` OK; `git diff --check`; commits no branch atual sem push; não tocar `/home/lucas/Projetos/hiby-sonix-ytm`.

### Pendências VERIFICAR

- API pública exata de "carregador conectado" (`power`/bateria; limite de carga/DAC em uso) e condição "enquanto em uso": idle com tela ligada? tempo? relação com `[power] screen_off_seconds`/standby.
- APIs de enumeração de álbuns/capas e reutilização de thumbnails do cache/DB sem decodificar na GUI; custo de memória de um pool de capas 128–192 px no R1.
- Custo real de transforms/imagens LVGL no X1600 (sem GPU) para pan + flips simultâneos; FPS/colunas viáveis no R1; possibilidade de usar canvas/image cache.
- Lista de overlays que devem pausar/ocultar o screensaver (quickpanel, volume, menu, GBA/GB, player) e comportamento ao rotacionar tela.
- Se versos/backface deve ser capa espelhada, placeholder ou cor neutra; direção/velocidade/duração iniciais após teste visual.

## Revisão 9 (etapa futura) — Mini-player persistente ao minimizar o Now Playing

**Status:** planejado; **não iniciar** antes de concluir as correções/entregas atuais (acento/backdrop, i18n/GBA e revisões anteriores). Sem código nesta revisão.

### Objetivo

- Quando o Now Playing for minimizado (swipe para baixo com `[screen] player_swipe_gestures` ligado, fechar/back ou gesto legado), manter um **mini-player fixo na parte inferior** da visão anterior enquanto houver reprodução carregada.
- O mini-player mostra **somente**: fundo com a **capa borrada do álbum** cobrindo todo o painel/barra, **nome da música à esquerda** e **botão play/pause à direita**. Um toque no painel (fora do botão) reabre o Now Playing.
- Corrigir a consistência dos gestos no modo `player_swipe_gestures`: minimizar é para baixo ⇒ restaurar é para cima, não swipe lateral deixado do legado.

### Aparência e dados

- Novo painel inferior persistente (`miniplayer`), largura total, altura compacta (~56–68 px, respeitando margem segura/estilo do tema; em Metro `theme_set_radius` = 0). Sem artista, álbum, progresso, prev/next ou estrela nesta etapa — apenas título + play/pause.
- **Fundo:** capa borrada da faixa atual, em modo cover (recortada/alinhada ao painel), atrás de um véu escuro/claro suficiente para contraste do texto e do ícone (usar helpers de contraste/tema existentes). Sem capa ou enquanto decode não chega, fallback para superfície do tema; nunca bloquear a thread GUI; reutilizar cache/coverloader assíncrono em baixa resolução ou `player_backdrop_image()` com `player_set_cover_release_cb` (sem alocar cópia full-screen por faixa).
- **Título:** uma linha, fonte do tema, ellipsis em texto longo, atualizado em troca de faixa/metadados (`device_state_get`/callbacks do player). Tocar no painel (exceto botão) chama `player_sheet_open(true)` e esconde o mini-player.
- **Play/pause:** botão à direita com área de toque confortável e ícone sincronizado com o estado real (play/pause, connecting, parado); alterna pelo mesmo caminho do transporte físico/quickpanel, sem abrir o Now Playing. Evento deve ser consumido sem vazar clique para o painel.
- Respeitar temas (Original/Metro, dark/light), todos os layouts do Now Playing e atualização de tema ao vivo.

### Visibilidade e integração

- Mostrar somente quando `!player_sheet_is_open()` e houver faixa/reprodução carregada (tocando ou pausada; ao limpar fila/parar sem faixa, esconder). Ao abrir o Now Playing, esconder imediatamente; ao fechar/minimizar, aparecer com animação discreta.
- Esconder em telas/modos de tela cheia ou sem sentido: GB/GBC/GBA, screensaver/standby/tela apagada, onboarding, quickpanel aberto (que já tem seu mini-player), popovers/modais/fullscreen; overlays de volume/menu podem ficar por cima do mini-player.
- Camada: objeto no `lv_layer_top()` (ou camada equivalente) acima das páginas e abaixo de `player_screen`/modais/quickpanel; revisar z-order com topbar/back/overlays. Não interferir em `sheet_under`, `switcher_set_player_return`, gestures de páginas ou `player_sheet_drag_active`.
- **Inset inferior:** páginas com listas/grades/ajustes roláveis precisam de espaço/respiro no bottom para o último item não ficar encoberto pelo mini-player (API compartilhada, ex. `miniplayer_inset_h()`; auditar home, gridpage, medialist, fila, busca, Settings, streaming). Conteúdo continua clicável/rolável acima do painel.
- Ciclo de vida via hooks do player (abrir/fechar sheet, play/pause, troca/limpeza de faixa, stop), tema e cover release; sem timer exclusivo de UI quando oculto; sem leak ao trocar faixa repetidamente.

### Gestos consistentes (decisão @965)

- Com `player_swipe_gestures` **ligado**:
  - No Now Playing: horizontais trocam faixa (já existente); **para baixo** minimiza e mostra o mini-player; **para cima no mini-player** restaura o Now Playing (toque no painel continua como alternativa).
  - O antigo abrir-o-player arrastando para a **esquerda** nas páginas anteriores deve ser desativado/ignorado nesse modo, para não haver dois eixos contraditórios; o antigo swipe horizontal de fechar no player também permanece desligado. Auditar chamadas `player_sheet_attach_drag(..., true)`/`sheet_drag_cb` para condicionar por `player_swipe_gestures()`.
  - Evitar conflito com scroll vertical de lista, gesto de voltar, `panel_edge`/quickpanel e áreas de controles; não abrir o player por engano ao rolar uma lista sobre o painel.
- Com `player_swipe_gestures` **desligado**: preservar o comportamento legado (horizontal abrir/fechar), mas o mini-player ainda aparece ao minimizar/fechar e o toque/swipe para cima nele pode restaurar o player.
- Avaliar animação vertical coerente (subir ao restaurar/descer ao minimizar) no modo gestos; se o custo/risco não compensar, manter o slide existente documentando a decisão (`VERIFICAR`).

### Plano de implementação (fases pequenas)

1. **Módulo e estado:** `miniplayer.c/.h` (ou extensão controlada do shell), criação/z-order, hooks de abrir/fechar/playback/tema/cover, regras de visibilidade; API de inset para páginas.
2. **Visual e ações:** painel com fundo borrado assíncrono, título, botão play/pause, toque para reabrir; sincronização com estado/ícone; fallback sem capa; audit de padding das páginas.
3. **Gestos:** swipe para cima no mini-player; desativar abertura horizontal legada quando `player_swipe_gestures` estiver ligado; conflitos com scroll/back/overlays; animação/ajustes finais.
4. **Verificação:** harness/GDB de visibilidade, ações, título, play/pause e gestos; layouts/temas; memória/RAM e ausência de leaks; build/smoke/diff check.

### Critérios de aceite

- [ ] Ao minimizar o Now Playing, o mini-player aparece na base da visão anterior com fundo da capa borrada, nome da música à esquerda e somente play/pause à direita; ao abrir o Now Playing ele some.
- [ ] Tocar no painel reabre o Now Playing; tocar no play/pause alterna a reprodução sem abrir o player; ícone e título sincronizam com mudanças externas (quickpanel, teclas físicas, troca de faixa).
- [ ] Com `player_swipe_gestures` ligado, swipe para baixo minimiza e swipe para cima no mini-player restaura; o antigo swipe lateral para abrir o player não atua nesse modo; com a opção desligada o comportamento legado continua funcionando.
- [ ] Mini-player oculto sem faixa, com Now Playing aberto, quickpanel/modal/overlay, GBA/GB, screensaver/standby/tela apagada; sem conflito com rolagem/voltar/controles; último item das listas acessível com o inset.
- [ ] Sem crash/leak em ciclos repetidos de abrir/minimizar/trocar faixa; sem decode/cover na thread GUI; RAM extra medida/limitada e sem regressão de blur/backdrop configurável.
- [ ] `make host -j$(nproc)` exit 0 sem warnings novos; smoke headless exit 124; `python3 tools/check-languages.py` OK (se tocar INIs/strings); `git diff --check`; commits no branch atual sem push; não tocar `/home/lucas/Projetos/hiby-sonix-ytm`; nunca commitar ROM/BIOS/saves.

### Pendências VERIFICAR

- Hooks exatos de estado de reprodução/título/playback e se o mini-player deve usar `player_backdrop_image()` emprestado ou cache borrado pequeno próprio; formato ideal do fundo (faixa horizontal cover vs tile).
- Z-order/lista de overlays que cobrem ou escondem o mini-player; comportamento com `quickpanel`, volume, popover, toasts, power menu e durante drag do player.
- Todas as páginas roláveis que precisam de inset inferior e possíveis conflitos com `coverflow`/`pulldown`/gesto de voltar/edge.
- Comportamento em rádio/podcast/streaming sem metadados completos e em rotação/landscape GBA.
- Animação vertical de abrir/fechar no modo gestos vs animação slide existente do sheet; strings de acessibilidade necessárias (se houver, 14 idiomas × R1/R3PII + mirror host).

## Revisão 10 (etapa futura) — Contraste adaptativo do foreground do Now Playing

**Status:** planejado; **não iniciar** antes de fechar as correções atuais de acento/backdrop. Pedido do usuário: detectar se a capa/fundo está claro ou escuro e trocar ícones/textos/botões do Now Playing entre branco e preto; com brilho do backdrop no máximo e capa clara, texto branco fica sem contraste.

### Regra visual

- Calcular a luminância efetiva do **fundo realmente exibido** (backdrop borrado + `[ui] player_backdrop_dim`, não só a capa crua) e escolher `#000000` ou `#FFFFFF` pelo maior contraste WCAG contra esse fundo (ponto de cruzamento ≈ luminância relativa 0.179: fundo mais claro → preto, mais escuro → branco).
- Aplicar como tokens locais do player (`player_ink`/`player_ink_secondary`) em todos os filhos do Now Playing sobre o backdrop: título/artista/álbum, tempos, labels auxiliares, ícones de transporte/menu/fila/repeat/speed/star e demais glifos monocromáticos; preservar cores de destaque (ex.: preenchimento/knob do slider e glifo do play em `chrome_accent`) ou validar contraste delas separadamente.
- Não inverter o tema global nem afetar quickpanel, listas, Settings ou outras páginas. Sem capa/backdrop (ex.: Metro sem backdrop, placeholder, antes do decode) manter o foreground atual do tema; em layouts que usem backdrop (Standard/Alternative/Waveform/Studio conforme o fundo visível) reavaliar ao trocar capa, tema, layout e ao mover o slider de brilho do backdrop; não fazer varredura de imagem por frame na GUI.
- Reutilizar `cover_relative_luminance`/lógica de contraste de `cover.c`; expor helper barato (ex.: luminância/`is_light` do backdrop atual em `cover.h`/`player.h`), atualizado junto com `apply_backdrop_dim`/`player_refresh_backdrop` e `apply_cover_result`. Garantir alvo de contraste (texto ≥4.5:1 e ícones ≥3:1 quando o par preto/branco permitir); registrar exceções quando um fundo médio não atingir ambos.

### Plano de implementação e aceite

1. Helper de luminância efetiva do backdrop + escolha preto/branco; testes unitários/GDB com capas sintéticas claras/escuras/médias e brilho 0/42/100.
2. Aplicar tokens de foreground ao vivo no Now Playing (todos os layouts e R1/R3PII), sem mudar tema global; atualizar em troca de capa/brilho/tema/layout; manter destaque de acento legível.
3. Verificar `make host -j$(nproc)` exit 0 sem warnings novos, smoke headless exit 124, `git diff --check`, GDB/frame em capa clara com brilho máximo (foreground preto) e escura (branco), sem regressão de blur/backdrop/acento/Metro; sem push, não tocar `/home/lucas/Projetos/hiby-sonix-ytm`.

### Pendências VERIFICAR

- Onde a luminância do backdrop pós-blur/pós-dim fica disponível com menor custo (`cover.c` worker vs amostragem no GUI) e se o brilho altera pixels ou só o desenho; API exata de estilo/recolor dos widgets do player em cada layout.
- Se `lyrics`/`Studio`/`Metro` usam o mesmo backdrop e como tratar o painel de letras e controles com cores fixas existentes.

## Revisão 11 — Auditoria de localização (raw keys na UI GBA/emulador)

**Status:** planejado; executar antes de novas features. Sem código nesta revisão.

### Problema reportado

- Na UI ainda aparecem nomes de chave crua em vez de texto traduzido, citados como `gearboy_gba`, `gb_empty_note` e similares (também suspeitos: `gba_empty_note`, `gba_settings`, `gba_shader_*`, `gba_orientation*`, `gba_landscape_mode_*`).
- Verificado: as chaves novas existem nos 14 INIs tracked do branch GBA (`sonix-packer/assets/{R1,R3PII}/usr/resource/sonix/language/*.ini`) e no mirror host do worktree GBA; o branch principal `metro-theme-cover-control-centre` não tem código/chaves GBA. Logo, raw key em runtime indica INI de idioma ausente/desatualizado (provavelmente `usr/resource/sonix/language` no host/stinkpad), build antigo ou chave não coberta em algum caminho/dinâmico — **VERIFICAR** qual combinação no ambiente do usuário.

### Objetivo

- Nenhuma chave `tr()`/label de UI deve aparecer crua em nenhum dos 14 idiomas, nos dois devices (R1/R3PII) e no mirror host do simulador.
- Cobrir todas as adições GBA/emulador recentes: tile/menu unificado GB/GBC/GBA, página de configurações (`gearboy*`, `gba_*`), shaders, orientação/paisagem, estados vazios/erro, menu in-game e Settings ▸ Screen/More.

### Ações

1. **Auditar referências:** listar todas as chaves usadas em `src/gui/{gba,gearboy,shell,settings}` por extração estática (`tools/extract_strings.py`/`check-languages.py`) e revisar usos dinâmicos (`make_view_choice`, arrays de labels, `settingsrow_*`, `tr(...)` indireto, `gui_notify_popup`, popovers). Comparar com todas as 14 línguas × R1/R3PII tracked + mirror host `sonix-player/usr/resource/sonix/language/*.ini`.
2. **Corrigir material:** adicionar/ajustar traduções reais para toda chave faltante, vazia, placeholder/igual à chave ou não traduzida; remover chaves mortas/duplicadas quando seguro; manter compatibilidade/downgrade das chaves antigas relevantes. Revisar especificamente `gearboy_gba`, `gba_empty_note`, `gba_settings`, `gba_shader_*`, `gba_orientation*` e strings de estado vazio/erro do emulador.
3. **Evitar regressão:** endurecer `tools/check-languages.py` (ou verificação dedicada) para acusar chave referenciada ausente em qualquer INI/língua, valor vazio, valor literal igual à chave (`foo = foo`) e casos dinâmicos conhecidos; rodar nos dois devices (`R1`, `R3PII`).
4. **Sincronizar runtime:** atualizar os 28 INIs tracked e espelhar os 14 INIs host no worktree/checkout usado pelo simulador; replicar no stinkpad (Syncthing) e reconstruir antes de validar. Confirmar que o app aberto está lendo o recurso atualizado.
5. **Verificação visual/UI:** alternar entre Português BR e English (e ao menos um terceiro idioma) e navegar por More → emulador (GB/GBC/GBA), configurações do emulador, menu in-game, orientação e shaders; não pode aparecer nenhuma chave crua. Se alguma tradução nova for adicionada, cobrir os 14 idiomas × 2 devices + mirror host.

### Critérios de aceite

- [ ] Nenhuma chave crua (`*_*`) visível na UI do emulador/menu/configurações em Português BR, English e demais 14 idiomas testados.
- [ ] `check-languages.py` acusa ausência/vazio/chave-como-valor e passa OK em R1/R3PII após correções.
- [ ] 28 INIs tracked + mirror host atualizados e sincronizados no stinkpad; build/execução remotos usam o recurso atualizado.
- [ ] `make host -j$(nproc)` exit 0 sem warnings novos; smoke headless exit 124; `git diff --check` limpo.
- [ ] Sem segredos/ROMs/BIOS/saves no repo; commits lógicos no branch correspondente sem push; não tocar `/home/lucas/Projetos/hiby-sonix-ytm`.

### Pendências VERIFICAR

- Nomes exatos das chaves cruas vistas pelo usuário (`gearboy_gba`, `gb_empty_note`, outras) e em qual tela/idioma.
- Se o problema está no runtime host/stinkpad (`usr/resource/sonix/language` desatualizado) ou em alguma língua/chave ainda faltante no branch GBA.
- Em qual branch/build o usuário testou (worktree GBA `gba-gpsp-skeleton` vs branch principal `metro-theme-cover-control-centre`, que não tem GBA).
- Cobertura de chaves para textos de estado/erro e caminhos dinâmicos no extractor atual.

## Revisão 12 — Correções reportadas: relógio `--:--`, lockscreen inesperada e backdrop ainda desalinhado

**Status:** reportado pelo usuário; **aguardando confirmação antes de investigar/corrigir**. Commits de referência no momento do relato: branch principal `metro-theme-cover-control-centre` = `3430c184924c678d72f830c36b54b2348429c076`; worktree GBA `gba-gpsp-skeleton` = `7a6b65d427ed7b7c87b58ed32ef33a0e29748a71`.

### Itens reportados

1. **Relógio sem hora:** topbar/relógio exibe `--:--` em vez da hora atual; verificar fonte de tempo, atualização periódica, fuso/locale, RTC do device e comportamento do simulador host; `--:--` só deve aparecer se a hora for realmente indisponível, nunca em operação normal. Checar se o sintoma ocorre em todas as telas, após wake/lockscreen, no host e no device.
2. **Lockscreen inesperada:** apareceu uma tela de bloqueio que o usuário não recorda ter habilitado e não encontra ajuste correspondente. Rastrear origem (config/default, gesto/toque acidental, tecla/botão físico, mudança recente de UI, condição de wake/standby), confirmar se é feature existente ou regressão, garantir que o padrão não bloqueie sem intenção e expor controle/descrição clara em Settings ▸ Screen/Display quando a feature existir; preservar comportamento de tela apagada/wake pretendido. **VERIFICAR** código/exposto do lock antes de decidir entre corrigir default, bug de acionamento ou apenas documentar/ajustar UI.
3. **Backdrop borrado ainda desalinhado / não parece espelho:** as correções anteriores (`5b6d35d`, `3430c18`) ainda não atendem ao resultado visual esperado. Reabrir `cover.c` (`make_backdrop`, `cover_blur_fill`, `backdrop_dim`) e o pipeline de renderização do backdrop; medir transform/posição/escala/orientação em relação à capa no Now Playing (todos os layouts e 480x800/480x720), incluindo flip/espelho real e recorte/esticamento. Comparar com a intenção do usuário ("como num espelho de fato") antes de alterar; criar teste/harness com capa de marcadores assimétricos para verificar alinhamento pixel-a-pixel, cantos e eixo de espelhamento, com blur 0/50/100. Não regredir blur configurável, dim, troca de capa/tema, Centro/Studio/letras/Cover Flow nem memória.

### Critérios de aceite (após confirmação)

- [ ] Relógio mostra hora corrente e atualiza corretamente em host e device; `--:--` somente em indisponibilidade real documentada.
- [ ] Lockscreen: origem identificada; não aparece inesperadamente sem ativação, existe controle claro (ou comportamento padrão corrigido) e não quebra wake/standby/telas de proteção existentes.
- [ ] Backdrop borrado alinhado/espelhado conforme intenção confirmada, verificado com capa de marcadores e blur 0/50/100 nos dois tamanhos e layouts; blur configurável preservado; sem regressão visual/memória.
- [ ] `make host -j$(nproc)` exit 0 sem warnings novos; smoke headless exit 124; `git diff --check`; i18n `check-languages.py` se tocar INIs; commits no branch atual sem push; não tocar `/home/lucas/Projetos/hiby-sonix-ytm`; preservar untracked e nunca commitar ROM/BIOS/saves.

### Pendências VERIFICAR (antes de codar)

- Causa exata do `--:--` (código da topbar vs ambiente do host/device, RTC/timezone).
- Origem exata da lockscreen e configuração existente; confirmar com o usuário em qual tela/gesto ela surgiu.
- Semântica visual desejada do "espelho" do backdrop (alinhamento/reflexão/recorte) e causa do desalinhamento residual nos commits atuais.

## Revisão 13 — Overlay de contraste no backdrop do Now Playing

**Status:** concluída no host (R13 @242, ajuste de opacidade escalonada @268); device R1/R3PII pendente. Implementado em `cover.c/.h` + harnesses; ver detalhes e evidência em `TO-DO.md` Revisão 13.

### Objetivo

Uniformizar o contraste do backdrop do Now Playing em fundos claros e escuros sem alterar o tema global. A cor do overlay segue a relação OR entre a luminância relativa WCAG do backdrop efetivo (pós-blur+dim) e o slider `[ui] player_backdrop_dim` (`m = max(luma_pct, slider_pct)`): `m >= 66` → overlay **branco**, senão overlay **preto**. A opacidade é **escalonada** pela intensidade efetiva `m`: em 66% exato é 0%; rampa branca 0% em 66% até 25% em 100%; rampa preta 0% em 66% até 15% em 0%.

### Regra visual e pipeline

- Aplicar **depois do blur + dim** (o fundo efetivamente exibido, incluindo `[ui] player_backdrop_dim`) e **antes do foreground** (texto, ícones, controles e acento).
- Limiar/cor: 66% por relação OR (limite/empate prioriza branco no ramo branco, mas em 66 exato a opacidade é 0%, sem efeito visual).
- Fórmulas com `m = max(luma_pct, slider_pct)` (escolha documentada para a rampa acompanhar também o slider de brilho): `m >= 66` → branco com `a_pct = 25*(m-66)/34` (clamp 0..25); `m < 66` → preto com `a_pct = 15*(66-m)/66` (clamp 0..15). Arredondamento inteiro (`a_pct` ao inteiro mais próximo; `a255 = (a_pct*255+50)/100`, clamp 0..255).
- Composição inteira sem estourar canal (`a` em 0..255, arredondamento +127/255): branco `c' = c + (255-c)*a/255`; preto `c' = c*(255-a)/255`.
- Sem varredura de imagem por frame na GUI: computar junto do backdrop/luminância cacheada (mesmo ponto de `cover_image_luminance`/`apply_backdrop_dim`/`player_refresh_backdrop`), sem alocação por frame.
- **Interação com a R10:** o overlay altera a luminância efetiva usada pela R10 para escolher ink preto/branco. A escolha de ink da R10 deve ser reavaliada **após o overlay** (luminância pós-overlay), não sobre o valor anterior.

### Métricas, critérios de aceite e VERIFICAR

- Medir contraste antes/depois do overlay (capas claras/escuras/médias, brilho 0/33/42/66/83/100, 480x800/480x720): texto ≥4.5:1, ícones ≥3:1, acento validado (preservado ou exceção documentada como na R10).
- Critérios de aceite: overlay aplicado somente no backdrop do Now Playing; nenhuma mudança de tema global; R10 reavaliada pós-overlay; sem varredura/alocação por frame; sem regressão de blur/backdrop/acento/Metro; host + device R1/R3PII.
- **VERIFICAR:** limiar de 66% em luminância relativa WCAG vs percepção visual; interação com o acento (slider/knob/play); aplicação/comportamento em lyrics, Studio e Metro (backdrop próprio ou ausente); validação visual no device R1/R3PII.

## Revisão 14 — Desambiguar gestos horizontais no Now Playing (duplo clique para lyrics)

**Status:** implementado no host (`c2a7242`); validação em device R1/R3PII pendente.

### Objetivo

Quando o gesto de deslizar para trocar de música estiver habilitado, alternar a página de lyrics deve ser feito por **duplo clique na capa**, e não por swipe esquerda/direita (que conflita com a troca de faixa). O swipe horizontal fica exclusivo para troca de música.

### Regra de interação e escopo

- Com o swipe de troca de música **ON**: duplo clique (double click/tap) na área da capa alterna lyrics (abre/fecha); swipe horizontal na capa troca de faixa e **não** alterna lyrics.
- Com o swipe de troca de música **OFF**: preservar o comportamento legado atual (swipe horizontal continua alternando lyrics, se for confirmado como comportamento atual), sem regressão de abrir/fechar o player ou gestos verticais.
- Cobrir todos os layouts do Now Playing que mostram capa (Standard, Alternative, Waveform, Studio e Metro; verificar quais expõem a capa e como o gesto chega a ela).
- Duplo toque deve ser reconhecido somente na capa: não disparar em outras áreas (títulos, controles, slider de progresso, letras, painéis, quickpanel/overlays) nem conflitar com single tap existente, play/pause, seek, zoom ou gestos verticais/back.
- Não alterar o gesto legado quando o swipe estiver OFF; sem alloc por frame, sem mudar layout/visual/tema global; preservar R7–R13 (incluindo ink/overlay do backdrop, blur/dim, GBA, Cover Flow, Metro).

### Critérios de aceite

- [ ] Com swipe de troca ON, duplo clique na capa alterna lyrics (abre e fecha) em todos os layouts com capa; single tap nas outras áreas e controles mantém o comportamento existente.
- [ ] Com swipe de troca ON, swipe horizontal na capa troca de faixa e não alterna lyrics; swipe vertical/close do player preservado.
- [ ] Com swipe de troca OFF, comportamento legado preservado (swipe horizontal de lyrics, se confirmado atual).
- [ ] Sem duplo toque disparando fora da capa, sem conflito com play/pause, seek, zoom ou overlays.
- [ ] Sem regressão R7–R13 (backdrop/ink/overlay, blur/dim, acento, Metro, GBA, Cover Flow, mini-player/screensaver); testes host (incluindo harness/eventos sintéticos se aplicável) e `make host` exit 0 sem warnings novos; smoke headless exit 124; `git diff --check`; commits no branch atual sem push.
- [ ] VERIFICAR no device R1/R3PII: duplo clique em cada layout, swipe horizontal trocando faixa sem lyrics, OFF legado, e ausência de disparos em outras áreas/overlays.

### Pendências VERIFICAR (antes de codar)

- Chave exata da configuração de swipe de troca de música (`[screen] player_swipe_gestures`, Settings ▸ Music; confirmar nome/local/leitura no runtime e telas onde aparece).
- Comportamento atual exato do swipe de lyrics com swipe de troca ON e OFF (`lyrics_drag_cb`/`sheet_drag_cb`/`player_swipe_cb`), incluindo single tap atual na capa e direção/limiar.
- Quais layouts do Now Playing mostram capa clicável/utilizável para o duplo clique (Standard, Alternative, Waveform, Studio, Metro) e como o evento chega à capa em cada um (objetos, bubbles, overlays, lyrics pane).
- Se já existe algum reconhecimento de duplo toque/duplo clique no projeto (LVGL `LV_EVENT_DOUBLE_CLICK` ou detector próprio) e qual o padrão de tempo/distância/indisponibilidade a reutilizar sem criar estado duplicado.
- Interação do duplo clique com single tap/play-pause/seek/zoom existentes na capa e com transições/animações de troca de faixa e de lyrics.

## Revisão 15 — Card do quickpanel com arte do álbum

**Status:** implementado no host (commits `29d1822`, `693bacc`, revisão `f367ed0`, correção de composição `e0b99a2`); validação visual em device R1/R3PII pendente.

### Objetivo e decisão

Adicionar uma opção que preenche o card do Now Playing do quickpanel com a arte do álbum: metade esquerda com gradiente da capa desfocada (escurecido se a capa for escura, clareado se clara pela luminância efetiva WCAG já existente) e metade direita com a versão original da capa; texto maior alinhado no topo esquerdo, com cor preta ou branca escolhida localmente por WCAG (não global), espaçamentos ajustados e sem sobreposição com controles/ícones.

- **Config:** `[quickpanel] album_art_card` (0/1, default **0** preserva o card atual), API `quickpanel_art_card_enabled()`/`quickpanel_art_card_set()` em `quickpanel.c/.h`.
- **UI:** Settings ▸ Appearance, toggle `appearance_quickpanel_art` + nota `appearance_quickpanel_art_note` (14 idiomas × R1/R3PII + mirror host; `check-languages.py`).
- **Pipeline:** `cover_build_art_card()` em `cover.c/.h` gera uma única imagem RGB565 WxH no worker (`coverloader_request_quickpanel_art()`), reutilizando a cache compartilhada do player (`cover_load_shared`) e o blur configurável existente, sem decodificação duplicada nem varredura por frame. Duas camadas full-card com o mesmo recorte/escala: original embaixo e cópia borrada/tonalizada em cima (42% de força: escurece se luminância < cruzamento WCAG, clareia se >), misturadas por máscara linear de opacidade 100% blur à esquerda → 0% à direita em toda a largura (`t=x/(w-1)`, `out=blur*(1-t)+orig*t`); `text_luminance` amostra o campo esquerdo de 48% do composto para escolha local do ink preto/branco (`e0b99a2`).
- **Layout do card (opção ligada):** fundo cobre o card inteiro; capa quadrada separada oculta; título `font_ui_26` e artista `font_ui_24` alinhados no topo esquerdo dentro dos 48% esquerdos; título/artista usam o ink local preto/branco do campo esquerdo (WCAG ≥4.5:1). O transporte ocupa a faixa inferior sobre scrim preto arredondado de 80% de opacidade com glifos planos brancos, disco do play branco e glifo do play no acento, garantindo contraste também sobre o fade e a capa original à direita (revisão `f367ed0`). Sem arte ou antes do worker responder, o card mantém o layout/fallback atual com a caixa quadrada de capa. Opção desligada restaura exatamente geometria/cores/fontes atuais.
- **Arquivos:** `sonix-player/src/gui/nowplaying/cover.c/.h`, `coverloader.c/.h`, `src/gui/shell/quickpanel.c/.h`, `src/gui/settings/appearance.c`, `sonix-player/Makefile`, `tools/test_quickpanel_art.c`, 28 INIs tracked + mirror host.

### Critérios de aceite

- [x] Opção `[quickpanel] album_art_card` default off preserva o card atual; ligada preenche o card com esquerda desfocada/tonalizada por luminância e direita original, texto maior no topo esquerdo, ink local preto/branco WCAG ≥4.5:1 e sem overlap com transporte/ícones.
- [x] Reusa cache/loader/blur existentes, custo assíncrono no worker, sem decode duplicado nem alocação/varredura por frame; 480x800 (card 450x334) e 480x720 (450x294), capas claras/escuras/médias, blur 0/50/100.
- [x] Harness `make test-quickpanel-art` (505 checks: borda direita=original, borda esquerda=blur tonalizado, máscara linear/monotônica em toda a largura, geometria/fronteiras dos marcadores sem compressão em blur 0/50/100; largura de borda 2/33/66 px em 450x334 e 2/19/37 px em 450x294) + GDB/captura real (gradiente linear 206→181→165→156→132 em 480x800 e 480x720, dois cruzamentos de luminância, fallback sem arte); sem regressão R7–R14, mini-player, Cover Flow, GBA/GB, Metro, outros estilos; `make host -j$(nproc)` exit 0 sem warnings; smoke headless exit 124; `check-languages.py` OK; `git diff --check` limpo; commits no branch atual sem push; sem sincronizar stinkpad.
- [ ] Device R1/R3PII: validar visualmente o toggle em Appearance, card nos dois painéis/temas com capas claras/escuras/médias, contraste percebido do texto/ícones e ausência de overlap; confirmar que o card existente (off) não mudou.

### Pendências VERIFICAR (device)

- Validar no R1/R3PII a legibilidade percebida do texto e dos glifos sobre o gradiente em capas reais (não só sólidas), incluindo capas coloridas/detalhadas e tema claro/escuro, e o arredondamento/clipping dos cantos do card.
- Confirmar que a opção fica no local esperado (Settings ▸ Appearance) e que o texto das 14 traduções da nota cabe nas linhas sem cortar no device.
- Verificar visualmente o card pequeno (480x720, 450x294) e o grande (480x800, 450x334), inclusive quando o card de controles está expandido (altura reduzida por `HANDLE_ROOM`), e o comportamento durante a troca de faixa/abertura do painel (fallback sem arte antes do worker responder).

## Revisão 16 — Antialiasing nas bordas das capas (Cover Flow e grade do screensaver)

**Status:** investigado; nenhum código escrito. Pergunta do usuário: seria possível um AA rápido tipo FXAA ou similar afetando só as bordas das capas no Cover Flow e na grade de álbuns do screensaver?

### Conclusão da investigação

- **FXAA de tela cheia não é a melhor opção:** é um passe de pós-processamento sobre o frame inteiro. No renderizador software do LVGL (X1600, sem GPU) exigiria buffer de tela cheia e passe extra por frame, afetaria todas as bordas (texto, ícones, widgets) e teria custo contínuo durante as animações. Restringir a capas exigiria stencil/máscara por objeto.
- **LVGL já tem AA nas transformações de imagem:** campo `antialias` em `lv_image_private.h:46`, API `lv_image_set_antialias`, default ligado quando `LV_COLOR_DEPTH > 8` (RGB565 = 16). O filtro é aplicado em `lv_draw_sw_transform.c:194`. A grade do screensaver escala capas com `lv_image_set_scale_x/y` (`screensavergrid.c:261-290`), então já usa esse AA.
- **Cover Flow:** o card frontal usa upscale bilinear (`coverflow.c:942-959`). O lateral `warp_side_h` (`coverflow.c:999`) usa amostragem nearest com alpha de borda; `warp_square` (`coverflow.c:424`) calcula a largura em 1/16 de pixel com alpha de borda. Aí há espaço real para melhorar só a borda.
- **Recomendação:** não implementar FXAA global. Fazer AA local à capa: refinar a cobertura/alpha da borda em `warp_side_h` e `warp_square`; no grid, se ainda houver serrilhado, pré-filtrar no coverloader ou aplicar feather de 1 px na máscara. Custo proporcional ao perímetro da capa, cacheável, sem afetar texto/ícones e sem alterar o LVGL.
- **Esforço:** pequeno–médio. Harness sugerido: capa em diagonal/xadrez e medição de pixels de borda.

### Critérios de aceite (se implementado)

- [ ] Bordas das capas no Cover Flow (frontal e lateral) e na grade do screensaver visivelmente suavizadas, sem serrilhado em diagonais e durante os flips.
- [ ] Nenhum efeito em texto, ícones, cantos de widgets ou outras imagens; sem passe de tela cheia.
- [ ] Custo aceitável no host e no R1 (sem varredura por frame além do necessário; resultados cacheados quando possível).
- [ ] Sem regressão R7–R15, blur configurável, Cover Flow, GBA/GB, mini-player e screensaver; `make host -j$(nproc)` exit 0 sem warnings novos; smoke headless exit 124; `git diff --check`.

### Pendências VERIFICAR

- FPS/RSS reais no R1 ao animar vários flips do screensaver e o Cover Flow com o AA local.
- Qual é a origem visual dominante do serrilhado percebido: borda da máscara da capa, escala nearest do warp lateral ou pré-filtro do coverloader.
- Se vale a pena expor uma opção de usuário ou deixar sempre ligado por ser barato.

## Revisão 17 (etapa futura) — Fork YouTube Music on-device

**Status:** planejado; nenhum código escrito. Ideia registrada para o futuro. Só no fork; não neste repo/branch.

### Objetivo e escopo

- Fork próprio do projeto, com a regra de "nunca extrair no device" do `AGENTS.md` alterada conscientemente, para permitir extração on-device.
- Cliente YouTube Music (YTM) nativo integrado ao player: busca/biblioteca, metadata e playback das faixas do YTM no R1.
- YTM não tem API/SDK oficial de playback. Caminho previsto: InnerTube (`music.youtube.com/youtubei/v1`, client `WEB_REMIX`, via `ytmusicapi` ou equivalente) para metadata/busca; playback via URL de mídia `googlevideo` com `signature`/`n` challenge e PO token/SABR.
- Referências já levantadas: `yt-dlp` issue 13037 e wiki `PO-Token-Guide`.
- Hardware alvo: Ingenic X1600 MIPS32r2, WiFi 2.4 GHz (`brcmfmac`), decoders AAC/Opus existentes, DAC CS43131; R1 com tela 480x800.

### Decisões e limites

- Manter o repo principal (e esta branch) sem nenhuma extração on-device. Todo esse trabalho vive apenas no fork.
- O fork assume explicitamente os riscos: InnerTube é não-oficial e instável; quebra exige manutenção contínua.
- Não incluir credenciais, cookies, tokens ou contas reais no código, em logs, em fixtures ou em commits.
- Respeitar limites de conta/ToS do YTM; risco de banimento de conta e questões legais ficam sob responsabilidade do fork/usuário.
- PO token/SABR fica como risco explicitamente isolado: se não for resolvível de forma aceitável, o playback pode não ser viável.

### Arquitetura em fases

1. **Prova de extração/stream no host:** em worker separado, obter metadata + URL de mídia (com `signature`/`n`) e tirar isso como stream decodificável no host, sem UI.
2. **Metadata e autenticação mínima:** integração InnerTube/`ytmusicapi` para busca, biblioteca e metadata; login mínimo sem persistir segredos de forma insegura no device.
3. **Playback, buffering e seek:** tocar stream no player, com buffer controlado, seek e troca de faixa; decoders AAC/Opus existentes.
4. **Cache/prefetch e UI:** cache de URLs/segmentos e prefetch em worker; tela de busca/biblioteca/fila integrada ao player existente.
5. **Offline/keep-on-card:** se viável, salvar faixas no microSD para ouvida offline; avaliar custo de armazenamento e formato.
6. **Validação no R1:** rodar o fluxo completo no device, medir consumo/estabilidade e decidir continuidade.

Regra transversal: extração e rede sempre em worker/cache, nunca na thread da UI.

### Mitigações de bateria e desempenho

- WiFi contínuo é o maior custo de energia; retries/buffering e tela vêm depois, e extração em worker + cache é leve.
- Prefetch da faixa seguinte e cache de URL/segmentos para reduzir conexões e reuso.
- Evitar retries agressivos e polling; backoff e falha explícita quando a rede cair.
- Manter a tela apagada durante reprodução quando possível.
- Fallback para reprodução local (microSD) quando a rede ou a extração falhar.

### Critérios de aceite futuros (se implementado)

- [ ] Prova no host: metadata + stream YTM decodificam e tocam em worker, sem travar a UI.
- [ ] Busca/biblioteca e autenticação mínima funcionam sem armazenar credenciais em claro.
- [ ] Playback com buffering, seek e troca de faixa estáveis; AAC/Opus via decoders existentes.
- [ ] Cache/prefetch reduzem conexões e consumo de WiFi; sem extração na thread da UI.
- [ ] Offline/keep-on-card (se viável) funciona a partir do microSD.
- [ ] Validação completa no R1 (fluxo, consumo, UI).

### Pendências VERIFICAR

- Consumo real de bateria/energia no R1 com WiFi contínuo, com prefetch/cache ligados e desligados.
- FPS/responsividade da UI durante extração/streaming e memória (RSS/VmPeak) em cada fase.
- Estabilidade da rede 2.4 GHz (`brcmfmac`) e comportamento em queda/retomada de WiFi.
- Viabilidade real de PO token/SABR no device e custo de CPU MIPS32r2 para o parsing/manutenção de sessão.
- Se offline/keep-on-card é viável em armazenamento, formato e tempo de cópia.
- Legalidade/ToS e risco de banimento de conta para o uso pretendido.

### Alternativas (não requerem fork)

- **Companion no PC:** `yt-dlp`/`ytmusicapi` + `ffmpeg` no PC falando Subsonic (o player já fala Subsonic), Jellyfin ou WebDAV.
- **Pré-sync desktop → microSD:** baixar no desktop e copiar ao cartão; reprodução local no player, sem rede nem extração no device.

Recomendadas antes de investir no fork.

## Revisão 18 — YTM via porte ap80 (caminho concreto, substitui PO/SABR da R17)

**Status:** Fases 0–3 FEITAS (2026-12-22). Fase 3: tile `ytmusic` 5º em `streaming.c`, `ytmpage_init`; ícones `{ytm,metro-ytm,ytm-badge}.svg` + `LICENSE-mdi.txt` gerados em `icons.{c,h}`; `trackmenu.c`/`player.c`/`playlistpage.c` com source/badge/details/show-album YTM, star gate, lossy; 34 chaves i18n novas (14 idiomas × 3 árvores, `check-languages.py` 1365 chaves). Verificação: `make host` exit 0 zero warnings, `diff --check` limpo, `make target` exit 0 + `check-abi` OK, smoke host exit 124. Estrela/playlist de conta YTM ficam para o `ytmsync` (Fase 4, aprovação separada). Fase 4 (extras) TAMBÉM FEITA (2026-12-22): `src/system/streaming/ytmsync.{h,c}` portado inteiro (favoritos em RAM, fila worker 1 slot, cache de playlists; ops favorite_toggle/album_favorite/playlist_add/create_with/remove/refresh/list; offline fora); wiring em `player.c`, `ytmpage.c`, `quickpanel.c`; lyrics YTM com caminho próprio por videoId em `lrclib.{h,c}`/`lyricsearch.c` (só `ytmcache_owns(path)` + registry; LRCLIB/local intactos); `playlistpage.c` não tocado (ap80 não usa ytmsync lá); i18n `ytm_favourites_failed` 14×3 (1366 chaves); `make host` 0 warnings, `diff --check` limpo, `make target` exit 0 + ABI OK, smoke 124. Sem commit/push. **ORDEM REFATORADA (2026-12-22): primeiro item da fila**, logo após notas/review das Revs 7-16 e antes do Rev 23. Usuário aprovou início e Fase 0. Branch `feature/ytm-ap80-port` criada a partir de `metro-theme-cover-control-centre` (worktree dirty carregou junto; sem stash/reset). Referência sparse em `/tmp/opencode/sonix-ap80-ref` (branch `ap80`). R17 continua como registro de risco/legais; viabilidade abaixo verificada lendo `ytm.c` (1993 linhas) e `ytmcache.c` do ap80, não só README/headers (headers ap80 têm trechos copy-paste do Tidal que não valem).

**Fase 0 — resultado (2026-12-22):**
- Busca anônima WEB_REMIX: 8 resultados.
- Player VISIONOS: `4D7u5KF7SP8`→251, `gx7GyiDZQms`→140, `HCfPhZQz2CE`→251, todos URL plain (`YTM_STREAM_FILE`), zero ciphered/bot.
- `ytmcache_start` em SD root temporário: 3/3 completos (Ogg Opus 6.1/9.8 MB; ADTS AAC 6.0 MB); ffprobe/ffmpeg decode exit 0 (Opus 369,64 s/600 s; AAC 15923 frames = 369,73 s).
- Portado: `src/system/streaming/ytm.{h,c}`, `ytmcache.{h,c}` (DASH/mp4flac cortado), `src/system/library/mp4adts.{h,c}`, `webmogg.{h,c}`, `streamkeys.{h,c}` seção `[youtube]`. `ytmsync.*` existe no ap80 (ref em `ytmpage.c:33`), fora desta fase. Constantes 360 px só em comentário `ytmpage.c:2409` (system zero).
- Verificação: `make host` exit 0 sem warnings novos; `make target -j12` exit 0; `check-abi` limpo; `git diff --check` limpo. Harness removido. Sem commit/push."

### Como o ap80 faz hoje (verificado no código)

- **Catálogo anônimo:** InnerTube `music.youtube.com/youtubei/v1/{search,browse,next}`, client `WEB_REMIX` (versão via config `[ytmusic] web_remix_version`, default `1.20251110.03.00`), `hl` config (default `en`), `gl` por idioma da UI (`lang_current()`: Português BR→BR, EN/sem mapa→US) ou config `[ytmusic] gl`. Parser por varredura: itens achados por nome de renderer (`musicResponsiveListItemRenderer`, `musicTwoRowItemRenderer`, `playlistPanelVideoRenderer`) em qualquer profundidade, campos por chave dentro do item; continuações por thread (`ytm_more_pages()`). Robusto a mudança de formato — manter assim, não trocar por paths fixos.
- **Player sem decipher/PO/n:** `youtubei.googleapis.com/youtubei/v1/player` com tabela de clients cujas URLs vêm plain — `visionos` 1.03, `visionos_102`, `android_music`, `android_vr`, `android_vr_old` (origem: patches Morphe `ClientType.java`). Ordem default config `[ytmusic] player_clients="visionos,visionos_102,android_vr"` (troca sem rebuild). Lê `streamingData.adaptiveFormats`, aceita só campo `url` plain (ciphered pula), itag **251 Opus** default / **140 AAC** fallback, `contentLength`, UA do client guardado p/ download, duração de `videoDetails.lengthSeconds`. `visitorData` vem das respostas de catálogo; em recusa bot/LOGIN renova via `browse FEmusic_home` (até 3/client). **Sem JS, sem PO token, sem SABR** — é isto que contorna o bloqueio central da R17. Risco residual troca de natureza: tabela de clients apodrece a cada poucos meses (mitigação já existe: config + patch pequeno de tabela).
- **IDs:** strings YT (videoId 11ch, channelId, browseId `VL...`/`OLAK5uy_...`) não cabem no `long` do padrão Tidal/Qobuz → FNV-1a 31-bit + registry em memória (8192 slots). Perde-se no reboot (linha vira não-tocável até relistar) — limitação aceita do ap80; arquivo cacheado `<id>.<ext>` continua achável por `ytmcache_find()`.
- **Cache = clone do tidalcache local:** `.local/ytm-cache`, teto 1 GB separado, prebuffer (toca antes do fim), `growfile`, turno de rede compartilhado (`streamturn.h:41` já tem `streamturn_register_abandon` local), prune LRU por atime, sweep a cada 10 faixas, sidecars `<file>.tags` (título/artista/álbum/album_id/track/cover_px) + `<id>.jpg`. Download FILE: Range 512 KB, remux ao voar — `mp4adts` (fMP4 AAC→**ADTS `.aac`**) / `webmogg` (WebM Opus→**Ogg `.opus`**), fallback cru `.m4a` se não-fragmentado; prebuffer alvo `max(256 KB, 12 s da faixa)`. Decoders locais já cobrem os dois destinos (`src/system/decode/decode.h:36,45` OPUS/ADTS). **DASH é código morto** (`ytm_dash_segment_url` retorna false): no porte, cortar `pump_dash/start_dash/mp4flac` do ytmcache (YAGNI), manter stub de 1 linha se a página referenciar.
- **Conta (opcional, real):** OAuth2 device-flow Google (`oauth2.googleapis.com/device/code|token`, scope `auth/youtube`), client do usuário tipo "TVs and Limited Input devices" em `[youtube]` do streaming-keys (nome ap80: `streamkeys_youtube_client_id/secret`), sessão em `ytmusic_session.ini` ao lado do config, refresh com margem 120 s transparente. `ytm_configured()` é **sempre true** (anônimo busca/toca); `ytm_can_sign_in()` só esconde botão de login. Favoritos: like/removelike, liked `VLLM`, álbums/artistas likados, playlists próprias + create/delete/edit; like de álbum = stub não-suportado (manter stub).
- **Capas:** URL já vem pronta nas listas (header ap80 "UUID" é ficção); resize cortando `=...` e sufixo `=w{cover_px}-h{cover_px}-l90-rj` (googleusercontent/ggpht), fallback `i.ytimg.com/vi/<id>/hqdefault.jpg`. `cover_px` config `[ytmusic] cover_size` default 320 (clamp 60–1200).
- **Lyrics:** `ytm_lyrics()` real — `next` → browseId `MPLYt...` → `musicDescriptionShelfRenderer` + footer de fonte (ex. LyricFind).
- **Mix:** `ytm_start_mix()` — `next` com `RDAMVM<videoId>` radio; 1 página, sem refill.

### Arquivos/deltas neste repo

- Novo: `src/system/streaming/ytm.{h,c}`, `ytmcache.{h,c}` (sem DASH), `src/system/library/mp4adts.{h,c}`, `webmogg.{h,c}`, `src/gui/streaming/ytmpage.{h,c}`.
- `streamkeys.h/c`: seção `[youtube]` opcional (accessors acima); sem chave = anônimo segue; nenhum segredo no repo (bin sealed regenerado pelo mantenedor).
- `main.c:2091-2093`: `ytm_init()` após `tidal_init()`; `ytmcache_set_root(sd_root)` + `ytmcache_clear_on_exit()` nos mesmos call sites do tidalcache (localizar via grep na implementação).
- `src/gui/streaming/streaming.c:20-25`: 5º tile `{"ytmusic", &icon_menu_ytm, &ytm_screen, ..., &icon_menu_metro_ytm}` (grid 2×3 aguenta; linha 3 hoje vazia). Ícones `icon_menu_ytm`/`icon_menu_metro_ytm` em `src/gui/shell/icons.h:244,309` via `tools/svg_to_lvgl.py` (SVG próprio simples).
- Cola player/queue: onde `tidalcache_owns/track_id/album_id` for usado (badge/star/show-album), adicionar equivalentes `ytmcache_*`; `ytmpage_init` registra `device_state_add_prepare_cb` (`device_state.h:124`, padrão `tidalpage.c:2885`); estrela só escreve se `ytm_logged_in()`.
- Settings: linha de qualidade no padrão `tidalpage.c:2589` (`tidal_set_quality`) → `ytm_set_quality()` (Opus 160 default / AAC 128, config `[ytmusic] quality`). Cover size fica config-only no MVP.
- Makefile **sem alteração**: `APP_SRCS` é `find src -name '*.c'` (`Makefile:230`) — arquivos novos entram sozinhos; nenhuma lib nova.
- i18n: extrair todas as chaves `tr("ytm_*")` dos arquivos portados (+ chaves da página) p/ os 14 idiomas × `{sonix-player/usr/resource, sonix-packer/assets/R1/usr/resource, sonix-packer/assets/R3PII/usr/resource}/sonix/language/`; rodar `tools/check-languages.py`.
- Painel: ytmpage ap80 tem constantes 360px — **não portar cego**; layout base = `tidalpage.c` local (480w já correto p/ 480x800 R1 e 480x720 R3PII).
- RAM (atenção R1): `YTM_BODY_LIMIT` 6 MB por resposta JSON em malloc — medir VmPeak na Fase 0/6; reduzir limite/tamanho de página se estourar.

### Fases

0. **Spike/gate (host, sem UI):** clonar sparse branch ap80; diff `ytm*/ytmpage` vs `tidal*/qobuz*` locais; inventariar constantes 360 e confirmar existência/escopo de `ytmsync.*` (listagem remota truncou antes de `ytm*`). Portar só system (ytm+ytmcache+remux+streamkeys) e provar: busca anônima + `ytm_track_stream` em ≥3 videoIds com URL plain (251 ou 140) + download/remux + decode no host. **Falhou (clients ciphered/bot em tudo) → PARAR**, valem as alternativas da R17 (companion PC/pré-sync); não tentar solver PO/n.
1. **System:** arquivos novos acima (DASH cortado) + `[youtube]` no streamkeys + wiring `ytm_init/set_root`. Tudo worker; `ytm_stream_t` grande alocado pelo caller (padrão tidal).
2. **GUI:** `ytmpage` adaptado 480w — tela principal (new releases `FEmusic_new_releases_albums`, playlists featured, likados/próprias se logado), busca com filtros songs/albums/artists/playlists-featured, páginas álbum/artista(álbums 1-shot)/playlist, `start_mix`, tela login device-flow só se `ytm_can_sign_in()`, single list screen reusada.
3. **Integração:** tile+ícones, cola player/star/badge/show-album, prepare_cb, settings qualidade, i18n 14×3.
4. **Extras (aprovação separada):** fonte YTM em lyrics — ao lado do LRCLIB em `player.c:2504`, só se `ytmcache_owns(path)` e registry resolver videoId, com rótulo da fonte; `ytmsync` se existir no ap80. Offline keep-on-card **fora**: cache continua transitório (sweep), offline segue decisão separada da R17.

### Critérios de aceite

- [x] Fase 0 aprovada no host (anônimo, ≥3 faixas, URL plain + decode) antes de qualquer UI.
- [x] Fases 1+2 (system+wiring+ytmpage 480w) portadas e verificadas host/target/ABI (2026-12-22); página ainda inalcançável até o tile da Fase 3.
- [x] Fase 3 (tile+ícones+cola player/fila/trackmenu+settings qualidade+i18n 14×3; 1365 chaves) — FEITA e verificada (2026-12-22). Fase 4 (extras) APROVADA e FEITA (2026-12-22): lyrics YTM + `ytmsync`.
- [x] Fase 4 (lyrics YTM + `ytmsync`, i18n 14×3) — verificada host/target/ABI (2026-12-22).
- [ ] `make host -j$(nproc)` exit 0 sem warnings novos; smoke headless exit 124; `git diff --check` limpo; `tools/check-languages.py` OK.
- [ ] Busca→play Opus (fallback AAC) sem congelar UI; fila/prefetch via prepare_cb; troca de faixa abandona download anterior.
- [ ] Tile visível sem nenhuma chave (anônimo); botão login ausente sem `[youtube]`; estrela/playlists só logado.
- [ ] `make target` + ABI check OK; spot-check R1 (480x800) e R3PII (480x720).
- [ ] Sem credenciais/tokens/cookies no repo; sem regressão R1–R17 (tile Metro, coverflow, GBA/GB, gestos).
- [ ] Sem push sem ordem; commits lógicos por fase.

### Pendências VERIFICAR (atualiza R17)

- Clients plain ainda respondem na data do porte (gate Fase 0) + rotina de atualização da tabela/`web_remix_version` (config-first; patch quando rotacionar).
- VmPeak/RSS no R1: JSON 6 MB + remux Range 512 KB + prebuffer.
- Bateria WiFi contínuo com prefetch (idem R17); estabilidade brcmfmac em queda/retomada.
- Registry: fila/sessão salva após reboot com arquivo cacheado mas sem videoId em memória — aceitar limitação ap80 ou persistir registry (só se doer).
- `ytmsync` existe no ap80? escopo entra Fase 4 ou morre.
- Legalidade/ToS/ban: inalterado da R17 — fork/usuário assumem.

### Outras features do ap80 para portar depois (registro, sem plano detalhado)

- Candidatas vistas no README ap80: Rockbox DSP (PBE/bass/treble/AFR/Haas), skins `.theme` + accent colours, fontes/icon packs, USB DAC mode, Audiobookshelf/Navidrome, estatísticas, estrelas, Cover layout, level meter.
- Skins (Glass), icon packs e fontes já têm plano na **Revisão 20** (abaixo).
- Cada uma vira revisão própria no PLAN.md quando o usuário pedir; avaliar tamanho e dependências antes de portar (algumas dependem de assets/skins do ap80, outras só de código).
- Base de comparação: `git -C /tmp/opencode/sonix-ap80-ref diff <upstream> ap80 -- sonix-player` ou commits um a um (`git log --no-merges <base>..ap80`).

## Revisão 19 — Pré-requisitos build target (aprovado usuário 2026-12-21)

**Status:** concluído 2026-12-21. Fedora 45. Verificado: `wget bison flex makeinfo` em /usr/bin; pkg-config sdl2 2.32.76, freetype2 26.6.20, opusfile 0.12, wavpack 5.9.0, alsa 1.2.16.1; 24 GB livre em /home; 12 cores. Base host já presente. Nenhum código alterado.

### Checklist (README.md:88-90,192-194)

- [x] Base host: `build-essential git pkg-config libsdl2-dev libfreetype-dev libopusfile-dev libwavpack-dev libasound2-dev`
- [x] Extra target: `wget texinfo bison flex`; disco livre ≥2 GB (toolchain MIPS compilada na fonte no 1º `make target`)
- [x] Variantes se distro ≠ Debian/Ubuntu: Fedora `README.md:80-82`, Arch `README.md:96` — detectar distro antes, não instalar comando errado
- [ ] Fora de escopo agora: deps packer `.upt` (`README.md:355` p7zip-full squashfs-tools genisoimage + perl) — só quando for gerar firmware, rota SD dev não precisa

### Execução/verificação (orchestrator)

1. Detectar distro (`/etc/os-release`) + checar pacotes/binários faltantes + `df -h` workspace.
2. Faltando e apt/dnf/pacman: instalar linha única comando distro. `sudo` pedindo senha/interação → parar, reportar comando exato p/ usuário rodar; nunca burlar (AGENTS.md).
3. Verificar: `command -v gcc make git wget bison flex makeinfo` + `pkg-config --modversion sdl2 freetype2 opusfile wavpack alsa`. Zero mudança em código/fonte.


### Notas build target (execução 2026-12-21)

- `sudo dnf install gmp-devel mpfr-devel libmpc-devel` necessário p/ pre-flight rockboxdev (libs host p/ toolchain); usuário instalou.
- Tarball `linux-3.10.108.tar.gz` veio truncado (31 MB vs 110570956 bytes): rebaixado, `gzip -t` OK; sobra parcial renomeada `tmp/rbdev-build/linux-3.10.108.partial` (extract rockboxdev.sh:183 pula dir existente).
- **Bug Makefile:216-219:** WAVPACK_URL/MIRROR apontam `.tar.bz2`, mas release 5.6.0 só tem `.tar.xz` (ambos 404; OPUSFILE 0.12 OK). Contorno local sem editar fonte: baixar `wavpack-5.6.0.tar.xz` do GitHub em `sonix-player/` + symlink `wavpack-5.6.0.tar.bz2 -> wavpack-5.6.0.tar.xz` (recipe checa `-f` e `tar xf` detecta compressão). Correção definitiva no Makefile = tarefa futura separada (não feita; regra plano-só).
- Build retomado: `make target -j12 > /tmp/sonix-target-build4.log` (rockboxdev completo; falta opusfile, wavpack, link `sonix_player`/`sonix_launch`, check ABI glibc 2.22).

### Falha de compilação alvo 2026-12-21 (proposta, não executada)

- **Sintoma:** `src/gui/gba/gbapage.c:17,59,63,77` `bool`/`true`/`false` undeclared no `make target`; `make host` deve passar.
- **Causa:** `gbapage.c` não inclui `<stdbool.h>` (só dirent/stdio/stdlib/string/strings/sys/stat). Host gcc 16.2.1 default gnu23 tem `bool` nativo (compila); target gcc 9.5.0 (rockbox toolchain) default gnu11 não tem (erro). Latente desde d1c2975.
- **Opções:**
  1. Mínimo (recomendado p/ destravar): `#include <stdbool.h>` em `gbapage.c`; rebuild `make target -j12`; corrigir outros arquivos se aparecerem (mesmo padrão).
  2. Prevenção: adicionar `-std=gnu11` ao `CFLAGS` compartilhado (`Makefile:65`) para host gcc 16 rejeitar o mesmo que target gcc 9.5 (rodar `make host` + `make target` p/ validar; pode expor mais includes faltando e código dependente de C23, se houver).
  3. Corrigir de vez o bug do WavPack: `Makefile:216-219` `.tar.bz2` → `.tar.xz` (URL e mirror GitHub), remover symlink local `wavpack-5.6.0.tar.bz2`.
- **Pendente decisão usuário/aprovação** para delegar (1+2+3) ao coder/orchestrator.

### Resultado build target 2026-12-21 15:01 — SUCESSO

- `make target -j12` exit 0 (log `/tmp/sonix-target-build7.log`); `check-abi: no symbol beyond glibc 2.22`; `sonix_player` 13 MB + `sonix_player_debug` 49 MB em `sonix-player/`.
- Correções aplicadas durante o build (aprovadas usuário):
  - `src/gui/gba/gbapage.c:4` `#include <stdbool.h>` (host gcc16 C23 mascarava).
  - `Makefile:68` `-std=gnu11` no CFLAGS + `Makefile:158-159` filter-out p/ C++ (host=target norma C).
  - `Makefile:221` WavPack `.tar.bz2`→`.tar.xz` (release 5.6.0 só xz; 404 antes).
  - `src/gba/core/memmap.c:59` `validate_addr_section_mips` 3º param removido (macro MIPS passava 2; só target).
  - `src/system/core/glibc_compat.h:51` guard `!defined(__ASSEMBLER__)` (mips_stub.S recebia `-include` com `.symver`).
- Próximo: instalar no R1. Rota rápida = dev build via microSD (binário `sonix_player` na raiz, switch Developer options). Firmware `.upt` exige `r1_original.upt` stock em `sonix-packer/` (ausente) + deps packer.

## Revisão 20 — Skins (Glass), icon packs, fontes + IBM Plex Sans Condensed (plano, 2026-12-22)

**Status:** Glass ADIADO pelo usuário (2026-12-22) após o gate: no ap80 não é skin isolada, é engine de skin inteira (`shell/theme.c`, parser `.theme`, whole skin, icon pack) + 28 temas; portá-lo exigiria decisão de escopo maior. **Ordem (2026-12-22): Glass precisa ser o ÚLTIMO item de tudo**, a não ser que o usuário desista; **icon packs + fontes ap80 + IBM Plex Sans Condensed** são o 4º da fila (depois do visualizer e antes de SimpleDark/iPod). Nada será portado agora. Branch de trabalho: `feature/ytm-ap80-port` (mesma das outras features; ou branch própria por feature se preferir commits separados). Fonte: `Fos4ity/sonix-ap80` branch `ap80` (referência sparse em `/tmp/opencode/sonix-ap80-ref`; expandir sparse paths quando a fase começar).

### O que o ap80 tem (verificado via API GitHub, 2026-12-22)

- Temas `.theme` em `ap80/sdcard/sonix-resource-overlay/themes/` (Mosaic, Nothing, Glass, Glass-Light + 21 do Compas, CREDITS.txt). Glass tema é pequeno (~370 B) porque a parte “whole skin” é código + assets, não só cor.
- Fontes em `ap80/sdcard/sonix-resource-overlay/fonts/custom/<Família>/`: AtkinsonHyperlegible, Comfortaa, Inter, JetBrainsMono, Lexend, Merriweather, Mosaic, Nothing Dot, Nothing, NotoSans, Nunito, Oswald, Quicksand, SourceSans3 (14 famílias).
- Icon packs em `ap80/sdcard/sonix-resource-overlay/icons/` (8 packs; nomes exatos: expandir sparse checkout do dir icons na Fase 0).
- No repo local HOJE: seletor de família de fonte já existe (`src/gui/fonts/fonts.h:87-91`: DEFAULT, INTER, ROBOTO, SEGOE; `fonts.c` lê `[ui] font_family`, carrega arquivos por família, fallback default). Não existe engine de `.theme` nem icon packs (`grep whole_skin|theme_load|skin_|icon_pack` em src/*.c → zero).
- Glass no ap80 vem dos PRs Sonix 159/160 (autor David Charles): Now Playing glass, menu glass, control centre glass 16 botões, e “Glass player with any skin” (4º layout em Player style). Foi “fitted here to the AP80's screen” → precisa reajuste 480x800.

### Escopo proposto (YAGNI: só o que o usuário pediu)

1. **Glass skin**: engine `.theme` (se ainda não houver no local), assets Glass/Glass-Light, telas glass (menu, Now Playing, control centre), switch “Whole skin”, botão “Glass player” no Player style. Adaptar constantes 360→480w/800h (não portar cego).
2. **Icon packs**: loader que lê packs do diretório de recursos, seletor em Appearance com preview, config `[ui] icon_pack`, fallback pack default; portar os 8 packs do ap80 (assets nas 3 árvores de recurso).
3. **Fontes**: generalizar o enum fixo para lista de famílias descobertas no diretório (ou estender enum, mínimo) + porta das 14 famílias ap80; seletor com preview; config `[ui] font_family` mantém compatibilidade.
4. **IBM Plex Sans Condensed**: nova família (Regular + Bold; itálico só se necessário). Fonte OFL do Google Fonts/IBM; licença `LICENSE-IBM-Plex.txt` junto. Nomes de arquivo `ibmplexsanscondensed.ttf` / `-bold.ttf` no padrão `FACE_FILES` de `fonts.c`.

### Arquivos/deltas previstos

- Assets: `sonix-player/usr/resource/sonix/{fonts,themes,icons}/...` + cópia em `sonix-packer/assets/{R1,R3PII}/usr/resource/sonix/...` (3 árvores iguais; script de cópia, não editar 3× à mão).
- Código GUI: `src/gui/fonts/fonts.{h,c}` (lista de famílias), `src/gui/settings/` (seletor fontes/icon pack/glass), `src/gui/shell/` (ícones/pack), `src/gui/player/` (glass Now Playing), `src/gui/controlcentre/` (glass CC).
- Engine de tema: onde o ap80 tiver (`grep -rn "\.theme" /tmp/opencode/sonix-ap80-ref/sonix-player/src` na Fase 0) → portar mínimo.
- i18n: chaves novas nos 14 idiomas × 3 árvores; `tools/check-languages.py`.
- Makefile: sem alteração esperada (glob de fontes; assets são runtime).

### Fases

0. **Inventário/gate**: expandir sparse checkout ap80 para `sonix-player/src/gui` (só paths relevantes: fonts, theme/skin, icons, player glass, controlcentre) e `ap80/sdcard/sonix-resource-overlay/{icons/*}`; diff contra local; listar arquivos e constantes 360. Nada editado.
1. **Fontes**: porta das famílias + IBM Plex Sans Condensed + seletor generalizado. Teste host (simulador) e target.
2. **Icon packs**: loader + assets + seletor + fallback.
3. **Glass skin**: engine + assets + 480w + Player style glass. Teste host e target.
4. **Integração/i18n/aceite**: 3 árvores de recurso iguais, check-languages, make host+target, ABI, spot-check R1/R3PII, commits lógicos.

### Critérios de aceite

- [ ] `make host -j$(nproc)` exit 0 sem warnings novos; `make target` + ABI check OK.
- [ ] Fonte IBM Plex Sans Condensed selecionável e renderiza (regular/bold) em 480x800; fallback default se arquivo ausente.
- [ ] Icon packs trocam sem reiniciar/crashar; pack ausente cai no default.
- [ ] Glass skin aplica em menu/Now Playing/control centre sem cortar em 480x800 (R1) e 480x720 (R3PII).
- [ ] Config antiga (`[ui] font_family` valor 0-3) continua válida.
- [ ] 3 árvores de recurso idênticas; `tools/check-languages.py` OK; sem push sem ordem.

### Pendências VERIFICAR

- Engine de tema já existe no local? (grep Fase 0)
- Icon packs ap80 dependem de nomes de ícones que o local tem? (inventário)
- IBM Plex Sans Condensed: pesos/itálico realmente usados? (só regular/bold no MVP)
- RAM R1: fontes extras em flash/SD, não todas carregadas juntas (carregar só a família ativa).

## Revisão 21 — Album grid (implementado, 2026-12-22)

**Status:** IMPLEMENTADO (2026-12-22) pelo orchestrator. Origem: [jgancedo/sonix-player](https://github.com/jgancedo/sonix-player) branch `feature/album-grid` (creditado no ap80). Config `[library] grid_view` (0=lista; bit1 albums+playlists, bit2 artists), `grid_columns` 2-4 (default 2, compat `album_grid`). Default = lista atual. Paths: `src/gui/library/medialist.{c,h}`, `playlistpage.c`, `src/gui/settings/musicsettings.c`, `src/gui/nowplaying/coverloader.h`, `src/system/library/library.{c,h}`, 42 INIs (14 línguas × 3 árvores). Verificado: `make host -j$(nproc)` exit 0 sem warnings novos (só `_GNU_SOURCE` pré-existente em `factoryreset.c`), `git diff --check` limpo, `check-languages.py` OK. `make target`/ABI não rodados (nenhum arquivo do target mudou).

### Estado local (antes do porte)

- `grep album_grid|cover_grid|grid_columns|COVER_GRID` em `sonix-player/src` → zero. Feature ausente.
- Listas atuais em `src/gui/library/` (albums, artists, playlists, all tracks) com Metro theme/layout já configurado → preservar.

### Escopo

- Grid de capas para álbuns, artistas e playlists; colunas 2/3/4 configuráveis.
- Setting `Cover grid` em Music > Library (config `[music] library_cover_grid` ou equivalente do fork; manter valor antigo/default lista).
- Tamanho de capa calculado da largura 480 (R1 480x800, R3PII 480x720), não constante 360 do ap80.
- Reuso do widget de lista existente; sem novo engine.

### Fases

0. Inventário: expandir sparse da referência nos paths `sonix-player/src/gui/library` e settings; diff das listas; achar chaves de config/i18n. Sem editar.
1. Portar widget grid + integração nas 3 listas + setting + i18n.
2. Verificar 480w: capas sem corte, 2/3/4 colunas, scroll, seleção, Metro preservado. `make host` + `make target`/ABI.

### Critérios de aceite

- [ ] Álbuns/artistas/playlists em grid 2/3/4 colunas; setting persiste; default = comportamento atual (lista) até usuário escolher.
- [ ] Sem regressão nas listas existentes e no Metro; `make host` sem warnings novos; `make target` + ABI OK.
- [ ] i18n nos 14 idiomas × 3 árvores; `check-languages.py` OK.

## Revisão 22 — Playlists M3U da pasta do cartão (plano, 2026-12-22)

**Status:** IMPLEMENTED (2026-12-22) — card folder mode ported: `music/card_playlists` config (default off), `SDM3U_` mirrors, read-only card playlist UI, SonixLink flag; i18n 14 langs × 3 trees; check-languages.py and build verified.
### Estado local (verificado por grep)

O M3U já existe neste repo, e bastante:

- `src/system/library/playlists.{h,c}`: leitura/escrita M3U, tabelas `M3U_<nome>`, marcador `#EXTM3U` + `PLAYLISTS_MARKER`, backup para `<card>/Playlist/<nome>.m3u`, import de `.m3u/.m3u8` soltos na raiz.
- `src/gui/library/playlistpage.{h,c}`: página das playlists do cartão, uma linha por arquivo.
- `src/system/library/library.c`: importa os `.m3u` marcados da pasta Playlist no primeiro scan; `GEN_PLAYLISTS`.
- `src/gui/library/filespage.c:178`: extensões `m3u, m3u8, cue`.

### Delta a verificar (antes de qualquer código)

- O que o `sd-playlists` do cbec-dev adiciona que o local não tem: usar `.m3u` do cartão como playlists **read-only direto** (sem importar para o índice), atualização automática quando o arquivo muda, ou nova UI? Comparar `playlists.c`/`playlistpage.c` do ap80 com o local no gate.
- Se o local já cobre: fechar a revisão como “já implementado” e não portar nada (YAGNI).
- Se falta só um comportamento: portar mínimo, mantendo o formato M3U existente e as playlists do índice.

### Fases

0. Gate: diff `playlists*`/`playlistpage*`/`library.c` (trechos M3U) ap80 vs local; listar deltas reais. Sem editar.
1. Se houver delta: portar mínimo + i18n; senão registrar “nada a fazer”.
2. Verificar: criar `.m3u` no cartão, ver na página, tocar, importar/backup continuam iguais; `make host` + `make target`/ABI.

### Critérios de aceite

- [ ] Comportamento do ap80 coberto ou explicitamente já existente (com evidência path:line).
- [ ] Sem regressão no import/backup/edição de playlists `M3U_` existentes.
- [ ] `make host` sem warnings novos; `make target` + ABI OK se houver mudança de código.

## Revisão 23 — Menu text mode + smooth animations (plano, 2026-12-22)

**Status:** solicitado pelo usuário (2026-12-22); nenhum código. **Ordem (2026-12-22): 2º da fila**, depois do YTM (Rev 18) e antes do visualizer (Rev 24). Origem no ap80: “Energy Saver, smooth page animations” e o modo de menu em texto (“menu text mode” da lista de features do fork). Branch `feature/ytm-ap80-port`.

### Estado local (verificado por grep)

- Animações já existem espalhadas (player cover/page, switcher, music tiles, equalizador), mas não há setting explícito “smooth page animations” encontrado.
- `text_mode`/`menu_text` → zero no `src`. Ausente.

### Escopo

1. **Menu text mode**: opção de exibir menus como lista de texto (sem tiles/ícones), config `[ui] menu_text_mode` (nome a confirmar do ap80), preservando o modo atual como default. Metro/ICON_THEME existentes não podem quebrar.
2. **Smooth animations**: setting para ligar/desligar animações de página (config `[ui] smooth_animations` ou nome do ap80), default atual. Liga/desliga só transições de navegação; animações críticas (player, progresso) não mudam de comportamento.

### Fases

0. Gate: expandir sparse da referência nos paths de shell/menu/settings; diff do que o ap80 tem vs local; nomes exatos de config, enums e chaves i18n. Sem editar.
1. Portar mínimo de cada opção + settings UI + i18n 14×3.
2. Verificar host e target: menções em texto renderizam 480w, tiles/metro continuam iguais com opção desligada, animações ligadas/desligadas sem travar. `make host` + `make target`/ABI.

### Critérios de aceite

- [ ] Text mode e smooth animations selecionáveis em Settings; persistência em config; default = comportamento atual.
- [ ] Metro, ícones e layouts existentes inalterados quando as opções estão no default.
- [ ] `make host` sem warnings novos; `make target` + ABI OK; `check-languages.py` OK.
- [ ] Sem conflito com o porte Glass (mesmos arquivos de tema/menu): executar depois ou coordenar um único agente.

## Revisão 24 — Porte de features do sonix-visualiser + otimização de capas (plano, 2026-12-22)

**Status:** PLANO SOMENTE. Usuário pediu (2026-12-22) para implementar do repo `josephmalam/sonix-visualiser`: tema `simpledark`, album grid de 4, playback view estilo iPod, visualizer ribbon, coverflow melhorado/mais eficiente, e otimizar carregamento de imagens/capas. Branch `feature/ytm-ap80-port`. Referência inventariada em `/tmp/opencode/sonix-visualiser-ref` (só pesquisa; sem código copiado). Nada delegado para edição ainda.

### Inventário da referência vs local (paths relativos a `sonix-player/`)

- **simpledark**: ref `gui/shell/theme.{c,h}` (modo `SIMPLE_DARK`, `THEME_SIMPLE_DARK_GAP 20`; theme.c ~430 linhas), `gui/settings/appearance.c` (~360), `gui/shell/gridpage.c` (raio 24, ícone de submenu 86), `gui/shell/topbar.c:790`, 31 SVGs `assets/icons/simpledark-*.svg` (de 281) + `icons.h`. **Não é engine `.theme`**: paleta C compile-time. Local só tem DARK/LIGHT/METRO (`theme.h:73-76`); zero `simpledark`.
- **album grid de 4**: ref `gui/library/medialist.c` (`ALBUM_GRID_COLUMNS 4`, gap 4, cache 8, preload/install 4, poll 25 ms; fixo, sem config). Local **já portou** (Rev 21): `[library] grid_view` + `grid_columns` 2-4 (default 2). Nada de código a portar; só decidir default.
- **iPod playback view**: ref `gui/nowplaying/ipodmode.c` 1.031 linhas + `.h`, tile em `gui/shell/morepage.c:36,49`, `assets/icons/ipod.svg`, 9 slots `COVERLOADER_IPOD_*`. Local sem arquivo. Depende de `player`, `library`, `playlists`, `power`, `device_state`, `topbar`, `switcher`; APIs de `coverloader` divergem (local 217 slots, ref 240).
- **visualizer ribbon**: ref `gui/nowplaying/visualiser.c` 1.678 linhas (default `VISUALISER_RIBBONS`; `draw_ribbons` L539-610, 72; também cassette/pulse/tunnel/sparks), `visualiser.h`, `system/audio/visualiser_audio.{c,h}` (~150+30), hooks em `system/audio/audio.c` (10), staging em `main.c`, menu em `gui/nowplaying/trackmenu.c:1824`. Local: **zero** visualizer ou captura de áudio para visual.
- **coverflow melhor**: ref `gui/nowplaying/coverflow.c` 2.352 linhas + `.h`, 10 slots (`COVERLOADER_COVERFLOW_COUNT 10`), `coverloader_prioritize`, fade, portrait + scrollwheel (49 refs). Local `coverflow.c` ≥3.000 linhas, 6 places base 84, sem prioritize. Forks divergiram: portar **delta**, nunca o arquivo inteiro.
- **imagens/capas**: ref `gui/nowplaying/coverloader.c` 816 linhas + `.h`, `cover.c` 3.149, `system/library/albumart.c` 1.251 (warmup do thumb DB), `system/image/jpeg_scaled.c` 169, `art_shrink.c` 166, `png_scaled.c` 11.025 B. Local já tem os mesmos módulos (`coverloader.c` 779, albumart, jpeg/art_shrink/png_scaled). Delta pontual.

### Escopo por item

1. **SimpleDark (tema)**: novo modo em `theme.h/c` com a paleta da referência, 31 SVGs (adaptar/regenerar com `tools/svg_to_lvgl.py`), ajustes de `gridpage`/`topbar`, opção em Appearance, i18n 14×3. Metro e ICON_THEME atuais preservados; default continua o atual.
2. **Album grid 4**: sem porte de código. Decisão pendente: manter `grid_columns` default 2 (atual) ou 4 quando `grid_view` ligado. Se 4, só default + doc/teste.
3. **iPod playback view**: portar `ipodmode.{c,h}` adaptando APIs locais (`coverloader` slots, `player`, `switcher`), tile em More, ícone `ipod`, i18n. Layout conferido em 480x800 (R1) e 480x720 (R3PII). Entrada/saída não pode quebrar player/fila.
4. **Visualizer ribbon**: gate antes de portar. Só o modo ribbon no MVP (cassette/pulse/tunnel/sparks fora). Requer captura de áudio no playback + framebuffer/staging; avaliar custo em MIPS/R1. Se o gate falhar (sem hook seguro, RAM/CPU alta), parar e registrar.
5. **Coverflow**: portar só deltas de eficiência/UX da ref (10 slots, `coverloader_prioritize`, fade, suporte scrollwheel/portrait se fizer sentido no R1). Manter geometria 480w já validada; medir antes/depois.
6. **Imagens/capas**: **medir primeiro** (startup, abrir lista, scroll do grid, troca de capa, coverflow). Portar só otimizações com ganho medido: prioritize do que está visível, warmup do thumb DB, decode JPEG já escalado, poda/LRU. Nada especulativo.

### Fases (gate antes de cada grupo)

0. **Gate/base**: expandir sparse só nos paths acima; diff pontual de `coverloader`, `coverflow`, `albumart`, `jpeg_scaled`; baseline de tempo/memória no host (e no R1 se houver medida) para imagens e coverflow. Sem editar.
1. **Baixo risco independente**: SimpleDark (tema + SVGs + settings) e default do album grid (se aprovado). Verificar host/target.
2. **Capas + coverflow**: otimizações de imagem medidas, depois deltas do coverflow; comparar baseline e reportar números.
3. **iPod playback view**: port + integração More/ícone/i18n; teste host e target.
4. **Visualizer ribbon (condicional)**: gate de captura de áudio e custo; se aprovado, port mínimo + menu; se não, registrar bloqueio e parar.
5. **Fechamento**: 3 árvores de recurso idênticas, `check-languages.py`, `make host` sem warnings novos, `make target` + ABI OK, spot-check R1/R3PII, commits lógicos sem push.

### Critérios de aceite

- [ ] SimpleDark selecionável e sem corte em 480x800/480x720; Metro/ícones atuais inalterados no default.
- [ ] Album grid com 4 colunas quando configurado; lista default preservada; sem regressão no 480w.
- [ ] iPod view abre e volta sem perder fila/posição; capa correta; sem crash em host/target.
- [ ] Coverflow mantém geometria atual e fica igual ou mais rápido que o baseline medido; sem stutter novo.
- [ ] Carregamento de capas igual ou melhor que o baseline medido, com números antes/depois; sem decode bloqueante novo na thread GUI.
- [ ] Visualizer ribbon só entra se o gate passar; caso contrário, bloqueio documentado.
- [ ] `make host` sem warnings novos; `make target` + ABI OK; `check-languages.py` OK; 3 árvores idênticas; sem push.

### Riscos

- Visualizer é o maior: mexe em thread de áudio/framebuffer e custa CPU no R1.
- Coverflow/iPod: forks divergiram muito; port cego quebra o layout 480w.
- SimpleDark: 31 SVGs + `icons.c` gerado; nomes de ícone podem colidir com Metro.
- Otimização de capas: sem baseline vira chute; medir antes.

### Decisões do usuário (2026-12-22)

1. Album grid: **default 4** quando `grid_view` estiver ligado (lista continua default de `grid_view=0`).
2. Visualizer: **todos os modos** (ribbon, cassette, pulse, tunnel, sparks), não só ribbon; gate continua obrigatório.
3. SimpleDark: **opção separada**, não substitui o dark atual.
4. Ordem (atualizada 2026-12-22): **(a)** otimização de imagens/capas — FEITO; **(b)** coverflow delta — FEITO; **(c)** visualizer todos os modos — 3º da fila geral, depois do Rev 23; **(d)** SimpleDark — 5º da fila geral, depois de icon packs/fontes; **(e)** iPod playback view — 6º da fila geral, depois de SimpleDark; **(f)** Glass Skin (Rev 20) fica por último de tudo. Ver “Ordem de execução vigente” no topo.

### Resultado coverflow delta (2026-12-22)

- Portado 1 delta (`coverflow.c:1837-1842`): bind do place mais perto do centro primeiro (ref `coverflow.c:866-878`) → prioriza `cover_thumb_cached` síncrono + fila do worker. Geometria/controles intactos. `coverloader_prioritize` já tinha entrado na fase de capas.
- Pulados com motivo: 10 slots (exigiria renumerar mapa + ~0,6–0,8 MB buffers; local mantém 6 places 84..89 + ALBUM_HEAD 90), fade `place_opacity` (esconderia capa nos extremos com CF_BEFORE=2/6), portrait/scrollwheel (mudaria geometria 480w validada; horizontal já configurável), artist no título/back snapshot/timing (UX/debug), retenção de warp/rotação de slot id (só medível; sem baseline R1).
- `make host` exit 0, 0 warnings novos citando `coverflow.c`; `git diff --check` limpo. `make target`/check-abi não aplicável. Sem commit/push.

### Resultado capas + grid default 4 (2026-12-22)

- Portado: `coverloader_prioritize` (ref→local), piso de decode JPEG 1.5x, `coverflow.c` (12 linhas, prioriza registro mais perto do centro), `medialist` `grid_columns` default 4 quando `grid_view` ligado.
- Baseline→depois (host, fila 24 capas 72 px + centro 210 px): tempo até capa central **442 ms → 24 ms** (mediana, 5 corridas; total da fila igual ~420–490 ms, só reordena); decode 210 px isolado 33 → 28 ms; pico RSS 13,4 → 12,8 MB.
- `make host` 0 warnings novos, `make target` + ABI OK (`no symbol beyond glibc 2.22`), `git diff --check` OK, `check-languages.py` OK.
- Caveat: scroll/troca de capa não medidos pelo app (sem Xvfb); piso 1.5x não conferido visualmente em tela.

## Revisão 25 — Background da visão de lyrics igual ao do tocador (correção, 2026-12-22)

**Status:** IMPLEMENTADO (2026-12-22, `player.c` +66/−79). Lyrics usa o stack do tocador: capa exibida vira cópia embaçada (`cover_blur_copy`, mesmo raio/dim do backdrop) sobre o backdrop original intacto (`studio_bg` no Studio, faixa do `player_menu` fora); nenhum fundo substituído. Metro forçado off (preto, sem blur). `make host` 0 warnings; `make target` exit 0 + check-abi OK; `git diff --check` OK; smoke host exit 124. Sem commit/push.

### Pedido do usuário (quase literal)

Na visão de lyrics da música, o background deve ser o **mesmo da visão do tocador**, inclusive com a **capa do álbum por cima** e o **background do tocador original por baixo**, mas **ambos embaçados igualmente**, **sem trocar a tela de fundo por outro background** como faz atualmente (e na firmware original).

### Estado local (verificado)

- `sonix-player/src/gui/nowplaying/player.c:1619-1620` `lyrics_screen_pic` + `lyrics_bg_generation`.
- `player.c:2916-2999` `lyrics_bg_worker`/`lyrics_bg_prepare`/`lyrics_bg_forget`: fora do Studio, ao puxar lyrics, gera um **blur full-screen do centro da capa** (`cover_blur_fill`, `cover.h:155-159`) em thread e o aplica em `studio_bg` (imagem de fundo full-screen) via `lyrics_look(true)` (`player.c:1991-2014`), escondendo os painéis (`cover_panel`, `player_menu` viram transparentes).
- `player.c:1923-1931` `lyrics_backdrop()`: Studio usa `current_backdrop`; demais usam `lyrics_screen_pic`; Metro usa NULL.
- `player.c:1956-1989` `player_ink_backdrop()`/`lyrics_backdrop_ink()`: escolhem a tinta pelo backdrop ativo (full-screen lyrics ou backdrop do player).
- Tocador (layouts não-Metro/Studio): `cover_panel` com `current_cover` (capa) + `current_backdrop` (blur do fundo do tocador atrás dos controles, ver `cover_load_player_images` em `cover.h:115-125`); Studio tem `studio_bg` como backdrop próprio.

### Comportamento desejado

- A visão de lyrics passa a exibir o **mesmo stack visual do tocador** por baixo do texto: capa do álbum em cima + background original do tocador por baixo, **ambos com o mesmo nível de blur** — em vez do `cover_blur_fill` full-screen diferente de agora.
- Não trocar o fundo para outro backdrop ao abrir lyrics; o que está atrás deve derivar/ecoar o backdrop do tocador atual.
- Texto/ícones continuam legíveis: tinta adaptativa (`lyrics_backdrop_ink`) calculada sobre o que estiver visível de fato.

### Ações

1. Gate no código: entender exatamente como o tocador compõe capa + backdrop em cada layout (Studio, não-Studio, Metro) e em que objetos LVGL (`studio_bg`, `cover_panel`, `backdrop_*`); decidir o menor caminho (ex.: reaproveitar os mesmos objetos/imagens com blur aplicado, em vez de criar `lyrics_screen_pic` diverge).
2. Implementar nos layouts não-Metro (preservar Metro, que não usa backdrop): blur igual nos dois layers do tocador; sem novo background full-screen substituindo o original.
3. Verificar `lyrics_look`, `lyrics_backdrop`, `lyrics_backdrop_ink`, `lyrics_bg_prepare/forget` e o caminho de troca de faixa/arrastar.
4. `make host` 0 warnings novos; `make target` + ABI OK se tocar target; smoke host.

### Critérios de aceite

- [ ] Ao abrir lyrics, o fundo é o do tocador (capa + background original, ambos embaçados igualmente), sem trocar para um blur full-screen distinto.
- [ ] Tinta das palavras/ícones legível sobre o resultado.
- [ ] Metro inalterado (preto, sem backdrop).
- [ ] `make host` 0 warnings novos; `make target` + ABI OK; sem commit/push.

## Revisão 26 — Grid de álbuns/artistas só com capas (2026-12-22)

**Status:** APROVADO pelo usuário (2026-12-22): na visualização de álbum em grade (4 colunas) mostrar **só as capas de álbum** — sem card, sem título, sem artista. Na visualização de artistas, **só as imagens** igualmente.

### Estado local

- `sonix-player/src/gui/library/medialist.c`: `panel_apply_shape()` :4009-4108 monta o tile do grid em coluna (`row->button` com pad/flex coluna, `row->icon` capa `g.cover`, `row->text` com `row->label` e `row->artist`; `grid_detail` põe artista sob o nome; `GRID_MARK_ROOM` reserva espaço do playmark). `medialist_grid_layout()` :867-880 calcula `tile_w`, `cover`, `text_gap`. `row_bind()` :1911-1975 preenche label/artist e posiciona tile.
- Grid ligado via `[library] grid_view` (bit1 álbuns+playlists, bit2 artistas); `grid_columns` default 4.

### Escopo

- Em modo grade (`p->grid`), para álbuns e artistas: tile = só a imagem da capa/artista, sem fundo de card, sem título, sem artista; `grid_tile_h` = capa (sem `text_gap`/fonte/`GRID_MARK_ROOM`); `row->text` escondido; `row->button` sem estilo de card/pad; preservar seleção (check) e playmark de forma que não corte a capa (ou sobrepor, como o check já faz).
- Lista normal e demais listas (tracks, playlists, gêneros etc.) inalteradas.
- Recalculo de pool/linhas (`row_y`, `row_at_y`, `lines` em `medialist.c:925-965`) coerente com a nova altura do tile; `grid_columns` 2-4 continua valendo.
- Sem i18n novo (a menos que surja texto).

### Critérios de aceite

- [ ] Grid de álbuns mostra só a capa, sem card/título/artista.
- [ ] Grid de artistas mostra só a imagem.
- [ ] Lista normal intacta; scroll/seleção sem crash; layout sem corte em 480x800/480x720.
- [ ] `make host` 0 warnings novos; `git diff --check`; `make target` + ABI OK se tocar target; sem commit/push.

### Resultado Rev 26 (2026-12-22)

- `medialist.c`: grid `grid_tile_h = g.cover`; botão do tile transparente (bg 0, pad 0), `row->text` escondido, ícone `g.cover`; check deslocado `-(pad+6)`, playmark BOTTOM_MID; ramo lista restaura bg/pad/texto. `grid_detail`/`detail`/`GRID_MARK_ROOM` removidos (mortos). `GRID_TEXT_GAP`/fontes mantidos (playlistpage).
- `make host` exit 0, 0 warnings; `git diff --check` limpo; sem target/header tocado (sem check-abi). Sem commit/push.

## Revisão 27 — Review das notas Revs 7-16 (item 0 da ordem, 2026-12-22)

**Status:** revisão concluída (só leitura; nenhum código). Resultado: quase tudo das Revs 7-15 já está **feito no host** em commits anteriores; resta validação no device e sincronização visual. Fonte extra: `TO-DO.md`.

- **R7 sleep/atalhos Now Playing:** feito host (`d56e3f0`); `trackmenu.c:1946-1948` tem `show_album`/`show_artist`/`sleep_timer`; fica device + sync visual. Depende de R9 (inset) e R23 (menu) se mudarem o popover.
- **R8 screensaver grade 3D:** feito host (`330e899`,`f7d74f5`,`fadb08a`), `screensavergrid.c`; `screensaver_covers_mode` default 1. Resta FPS/RSS/memória real no R1. Conflita com R16.
- **R9 mini-player:** feito host (`5c991e1`…`d4fff40`); dock 72 px, capa borrada, título, play/pause. Fica device. Inset inferior cruza R21/R22/R26.
- **R10 contraste adaptativo:** feito host (`37345d8`,`637cd9c`,`a5e93dc`); `player_ink` pós-blur+dim. Fica device. `cover.c` compartilhado com R13/R15/R24.
- **R11 auditoria i18n GBA:** feito host (`eedb925`,`118ae8e`,`644bb23`); 914 chaves × 14 línguas OK; checker agora acusa ausente/vazio/chave-como-valor (1323 keys). Fica stinkpad + device.
- **R12 relógio/lockscreen/backdrop:** feito host (`608712e`,`d515b5b`,`bbd9fd8`); “lockscreen” = grade de capas; harness backdrop 483/483. Único VERIFICAR que bloqueia: confirmar com o usuário se o espelho é vertical (Y) ou horizontal (X). Device pendente.
- **R13 overlay de contraste:** feito host; rampas branco 0-25%/preto 0-15%, `m=max(luma,slider)`, pós-dim e pré-foreground. Fica device (limiar visual).
- **R14 gestos horizontais:** feito host (`c2a7242`,`3e05710`); duplo tap 400 ms/60 px; controlado por `[screen] player_swipe_gestures`. Fica device.
- **R15 card quickpanel com arte:** feito host (`29d1822`,`693bacc`,`f367ed0`,`e0b99a2`,`5e32564`); `[quickpanel] album_art_card` default 0; harness 505/505. Fica device + notas traduzidas.
- **R16 AA nas capas:** **aberta** (só investigação). AA parcial já existe (`warp_square` alpha 1/16 px em `coverflow.c:96,495`; grade usa AA nativo LVGL via `lv_image_set_scale_x/y` em `screensavergrid.c:261-290`). VERIFICAR bloqueante: FPS/RSS no R1 e origem do serrilhado. Conflita com Cover Flow alterado em R24/R26. Nota: `TO-DO.md` R16 é outra feature (memória de scroll) — numeração divergiu.

**Ação pendente do usuário:** responder o VERIFICAR da R12 (espelho do backdrop vertical Y ou horizontal X). Nada a implementar das Revs 7-15 antes do device; R16 fica em aberto.

## Revisão 28 — Correções quickpanel/mini-player/player YTM + font-weight/Roboto + status bar (2026-12-23)

**Status:** solicitado pelo usuário (2026-12-23), executar agora. Branch `feature/ytm-ap80-port`.

### Itens reportados

1. **Quick settings mini-player (card de arte):** campo de texto com artista/álbum não ocupa a largura inteira do card; overlay com a capa desfocada do álbum mascarado por gradiente esquerda→direita 100%→0% não funciona. Refs: Rev 15 (`cover_build_art_card`, `cover.h:161-169`, `[quickpanel] album_art_card` default 0), `src/gui/shell/quickpanel.c`, `cover.c`.
2. **Mini-player com YTM:** ouvindo música do YTM, o mini-player ao deslizar para baixo não aparece na parte de baixo da tela. Verificar gate/visibilidade por origem (`miniplayer.c`, `player.c`, `ytmcache_owns`/`ytm` source).
3. **Player troca de faixa sem capa:** ao deslizar para a próxima música, se a capa da próxima ainda não carregou, a animação de mudança não aparece com o placeholder no background embaçado, que deve sempre acompanhar a capa com a animação de deslizar. Refs: `player.c` troca de faixa/backdrop, `cover.c`.
4. **Fontes:** opções de font-weight para as fontes da UI e verificar alinhamento vertical da Roboto (parece mais baixa que as outras). Refs: `src/gui/fonts/fonts.{c,h}`, `src/gui/settings/appearance.c`, assets de fontes nas 3 árvores.
5. **Status bar:** não está acompanhando o tema dinâmico da UI, ou está numa cor ligeiramente off. Refs: `src/gui/shell/topbar.c`, tokens de cor/tema dinâmico (`theme.c`, dynamic accent).

### Ações

1. Gate rápido por item (reproduzir/entender no código) e corrigir com mudanças mínimas; sem quebrar defaults atuais.
2. i18n se houver chaves novas: 14 idiomas × 3 árvores + `tools/check-languages.py`.
3. Verificação: `make host` exit 0 sem warnings novos; `make target -j12` + check-abi ("no symbol beyond glibc 2.22"); `git diff --check`; smoke host. Sem commit/push.

### Critérios de aceite

- [ ] Texto do mini-player do quickpanel ocupa a largura do card; gradiente 100%→0% da capa desfocada visível.
- [ ] Mini-player aparece ao deslizar para baixo tocando YTM.
- [ ] Troca de faixa mostra sempre a animação de deslizar com placeholder/backdrop mesmo antes da capa carregar.
- [ ] Opção de font-weight disponível e aplicada; Roboto alinhada verticalmente como as demais.
- [ ] Status bar acompanha o tema dinâmico (cor correta).
- [ ] `make host` 0 warnings novos; `make target` + ABI OK; `check-languages.py` OK; sem commit/push.

## Revisão 29 — Tema Metro aplica layout Metro no player (2026-12-23)

**Status:** pedido do usuário ("eu quero que o tema metro mude o visual padrão do player para o metro também"); planejado, aguardando Rev 28 terminar (agentes em `player.c`/`theme.c`).

### Escopo
- Ao selecionar o tema Metro em Appearance (`theme_set_mode(THEME_MODE_METRO)` / `appearance.c:233-237`), aplicar `player_layout_set(PLAYER_LAYOUT_METRO)` (`src/gui/nowplaying/player.c:6456`), persistindo `[screen] player_layout_alt=3`.
- Com tema Metro ativo no boot (`theme_is_metro()`), se o layout salvo ainda for o padrão Standard (0), usar layout Metro; escolha manual posterior de outro layout continua respeitada.
- Não alterar tema Dark/Light nem o layout manual escolhido fora do tema Metro.

### Verificação
- `make host` exit 0 sem warnings novos; `make target -j12` + check-abi; `git diff --check`; smoke host. Sem commit/push.

## Revisão 30 — Download YouTube Music com tags e diretórios estruturados (2026-12-23)

**Status:** pedido do usuário ("E as funções de download do youtube music com tagging e organização em diretórios estruturados"; já pedido antes em 2026-12-22). Implementar em paralelo à Rev 28 (arquivos disjuntos: `ytm*.c/h`, `ytmcache.*`, `ytmpage.c`, `trackmenu.c`).

### Escopo
- Baixar faixa YTM (e álbum/playlist em fila best-effort) para o cartão SD, persistente, fora do cache `.local/ytm-cache`.
- Estrutura: `<sd_root>/Music/YouTube/<Artist Name>/<Year> - <Album Name>/<Track Number> - <Track Name>.<ext>`.
- Extensão pela qualidade configurada: `.opus` (Opus 160 default) ou `.aac` (AAC 128), via remux existente (`webmogg`/`mp4adts`).
- Tagging (decisão do usuário 2026-12-23): **tags embutidas**, SEM arquivos sidecar `.tags`/`.jpg` — Ogg/Opus Vorbis comments (`TITLE`, `ARTIST`, `ALBUM`, `ALBUMARTIST`, `TRACKNUMBER`, `DISCNUMBER`, `DATE`, capa `METADATA_BLOCK_PICTURE`) e AAC/ADTS ID3v2 (`TIT2`, `TPE1`, `TALB`, `TPE2`, `TRCK`, `TPOS`, `TDRC`, `APIC`); leitor/scanner e decoders (`opusdec`, ADTS) devem ler/tocar o arquivo com tags embutidas (gate).
- Sanitização FAT32: `\/:*?"<>|` e control chars → `_`, sem espaço/ponto final, limite ~120 chars por componente; campos vazios → fallback (`Unknown Artist`, `Unknown Album`); ano desconhecido sem prefixo `Year - `; `track_number` 0 → sem prefixo de número; número com 2 dígitos.
- Escrita atômica (`.part` → rename); colisão de nome: não sobrescrever sem necessidade/renomear; progresso/erro na UI; i18n 14×3 se novas chaves.
- Reusar worker/thread único de rede/remux; não travar UI; scanner da biblioteca indexa na próxima varredura/refresh (gate decide se chama refresh).

### Verificação
- Gate host: obter ano/track number de faixa/álbum (`ytm_album_t.released`, browse `MPREb_…`), download real Opus/AAC, conferir paths/tags/capa; `make host` 0 warnings; `make target` + check-abi; `git diff --check`; smoke. Sem commit/push.

## Revisão 31 — Capa da próxima faixa, pesos Medium/SemiBold e teclado landscape (2026-12-23)

**Status:** pedido do usuário, executar agora. Branch `feature/ytm-ap80-port`.

### Itens
1. **Delay ao carregar capa da próxima faixa:** ao trocar de faixa há atraso grande até aparecer a capa, mesmo tocando faixas do mesmo álbum (que têm a mesma capa). Gate: rastrear `player.c`/`coverloader.c`/`cover.c` (mudança de faixa, extração de arte por arquivo, cache/prioridade, preload da faixa seguinte); corrigir reutilizando a capa do álbum/faixa anterior quando a arte for a mesma e/ou pré-carregando a próxima capa antes da troca; sem travar a UI nem regredir troca de faixa/slide.
2. **Peso de fonte Medium/SemiBold:** hoje `[ui] font_weight` = Regular (0) / Bold (1) (`fonts.h:96-104`, pills em `appearance.c:451-456`). Adicionar Medium e SemiBold (preservar valores 0/1 existentes, novos 2/3), arquivos de fonte correspondentes por família nas 3 árvores de recurso (`sonix-player/usr/resource/sonix/fonts` e `sonix-packer/assets/{R1,R3PII}/usr/resource/sonix/fonts`), fallback quando a família não tiver o peso; métricas alinhadas (Roboto). i18n 14×3 (pills novas) + checker.
3. **Teclado em landscape (default desligado):** nova opção de configuração `[keyboard] landscape` (ou equivalente no bloco de teclado) bool default false + toggle em Settings do teclado; quando ligada, o teclado (`src/gui/shell/keyboard.c`) é exibido em modo landscape (layout/rotação 90° ocupando a tela, teclas maiores/mais confortáveis); quando desligada, comportamento atual idêntico. Gate verifica viabilidade de rotação/transformação LVGL 9.6 ou layout landscape próprio sem quebrar predictions, caret, acentos, T9/layouts e todos os chamadores de `keyboard_create`. i18n 14×3 + checker.

### Verificação
- `make host` exit 0 sem warnings novos; `make target -j12` + check-abi glibc 2.22; `git diff --check`; smoke host; check-languages. Sem commit/push.

## Revisão 32 — Menu text-only no estilo Zune/Metro do repo ap80 (2026-12-23)

**Status:** pedido do usuário: o menu com "text only" (`[ui] text_menu`) local está como lista simples e não estilizado como o repo de referência (estilo Zune Metro). Corrigir paridade visual com `Fos4ity/sonix-ap80` (`/tmp/opencode/sonix-ap80-ref/sonix-player/src/gui/shell/gridpage.c:621-1600+`).

### Escopo
- Portar o visual completo do text menu do ap80: fonte grande/magra (~46px) em minúsculas para cada tile, subtítulo em maiúsculas pequeno (~14px, letter-space) com os nomes dos itens da página destino, heading gigante (~132px) desbotado atrás da lista com o nome da página, entrada/saída palavra-a-palavra (animação de voo para o heading ao tocar, fade/transição), scroll horizontal para textos longos, sem ícones/cards.
- Manter `[ui] text_menu` e toggle atual em Appearance; aplicar em todas as páginas de tiles (main menu e subpáginas que usam gridpage).
- Respeitar tema Metro/Dark/Light e `[ui] animations` (motion), teclado, i18n atual; sem novas chaves salvo se necessário.
- Cuidado com conflito: Rev 31 item 2 (fontes) ainda mexe em `fonts.c/h`/`appearance.c`; coordenar/esperar antes de tocar `fonts.*` para adicionar helper de abrir face em tamanho custom (ex.: `fonts_preview_open`/`fonts_get_custom` do ref), ou usar solução equivalente sem conflito.

### Verificação
- Host visual/funcional: text menu com heading gigante, palavras minúsculas e subtítulos; toggle liga/desliga; `make host` exit 0 sem warnings novos; `make target -j12` + check-abi; `git diff --check`; smoke. Sem commit/push.

## Revisão 33 — Contraste adaptativo na tela de bloqueio (2026-12-23)

**Status:** bug reportado pelo usuário antes do build final. A tela de bloqueio nativa que mostra a capa do álbum não muda a cor da fonte conforme o fundo desfocado: com background em 100% de brilho a fonte continua branca e fica quase ilegível; deve inverter o texto (claro/escuro) segundo a luminância do fundo visível, como o `player_ink` da R10.

Gate: localizar o código da lockscreen (`src/gui/settings/screensaver.c` e afins; relógio/título/artista/faixa de info sobre capa/fundo) e a fonte atual da cor (branca fixa). Calcular a adaptação sobre a área/faixa onde o texto é desenhado (ou backdrop atrás dele), respeitando o slider de brilho/contraste configurado (100% etc.), com texto escuro sobre fundo claro e claro sobre fundo escuro; cobrir capa real, placeholder sem capa e mudanças de faixa/tema. Verificar `make host` 0 warnings, target+ABI, diff, smoke; incluir prova host com fundo claro/escuro (ex.: harness/captura se possível). Sem commit/push.

## Revisão 34 — Background embaçado do layout Alternate (2026-12-23)

**Status:** solicitado pelo usuário. Aguarda Rev 33 (lockscreen, possivelmente mesma área `player.c`/`cover.c`) para evitar conflito de edição; depois delegar gate+fix.

### Problema
No modo de layout "Alternate" do tocador (`PLAYER_LAYOUT_ALTERNATIVE`, `player.c`), o background embaçado aparece apenas na parte de baixo da tela, não sob a capa do álbum. Deve usar o mesmo background completo que a tela de lyrics (Rev 25: capa exibida + backdrop original do tocador, ambos desfocados, preenchendo a tela inteira, sem faixa restrita).

### Escopo / critérios
- Gate em `player.c` (render do layout Alternate: backdrop/fundo/cover/faixas) e `cover.c` para ver por que só cobre a parte inferior.
- Aplicar o mesmo preenchimento full-screen do lyrics ao Alternate (backdrop/capa borrada atrás da capa do álbum e do restante da UI), preservando tinta adaptativa (`player_ink`), troca de faixa/slide, placeholder, temas (Metro/Dark/Light) e 480x800 / 320x640.
- Verificar `make host` 0 warnings novos; `make target -j12` + check-abi glibc 2.22; `git diff --check`; smoke host. Sem commit/push.

## Revisão 35 — Configurações de fonte e brilho do highlight das lyrics (2026-12-23)

**Status:** solicitado pelo usuário. Aguarda Rev 33/34 (mesma área `player.c`) para evitar conflito; depois delegar gate+implementação.

### Escopo
- Setting de tamanho da fonte das lyrics (ex.: pequeno/médio/grande ou escala em %, default = tamanho atual) persistido em config (ex.: `[lyrics] font_size`) e aplicado ao vivo na tela de lyrics (`player.c`, textos de lyrics; considerar CJK/acentos e 480x800/320x640).
- Setting de brilho da cor de highlight da linha ativa (ex.: slider/pills 0-100%, default = valor atual) persistido (ex.: `[lyrics] highlight_brightness`) e aplicado ao cálculo/estilo da cor da linha ativa (com contraste legível sobre backdrop claro/escuro, preservando `player_ink` e temas).
- UI de configuração no lugar adequado (Settings/Player ou menu do tocador, seguir padrão das outras opções), labels i18n 14 idiomas × 3 árvores + `tools/check-languages.py`.
- Verificar host (mudança ao vivo sem reiniciar, defaults iguais ao atual), `make host` 0 warnings novos, `make target -j12` + check-abi glibc 2.22, `git diff --check`, smoke host. Sem commit/push.
- **Clarificação (2026-12-23):** o setting de tamanho de fonte deve aplicar-se a **todas as linhas de lyrics** (linhas anteriores/seguintes não-ativas e a linha highlighted), não só à linha ativa; todas crescem/diminuem juntas mantendo a hierarquia atual (highlighted continua com destaque próprio).

## Revisão 36 — Tema claro/escuro automático por horário (2026-12-23)

**Status:** solicitado pelo usuário, executar agora. Branch `feature/ytm-ap80-port`.

### Pedido
- Opção para alternar automaticamente entre tema claro e escuro quando um deles estiver escolhido.
- Das **18:30 às 06:30** o tema efetivo será escuro; das **06:30 às 18:30**, claro.
- Tema Metro não é afetado. Preferência explícita do usuário (Dark/Light/Metro) deve ser preservada.

### Escopo
- Novo setting booleano (ex.: `[ui] theme_auto_schedule`, default false) em Appearance perto de Dark/Light/Metro (`appearance.c:149-318`, `theme.c:430-448`).
- Guardar escolha base distinta do modo efetivo para o toggle não perder Dark/Light escolhido; ao desligar volta ao escolhido.
- Aplicar no boot, ao mudar o setting/tema e na virada 06:30/18:30 com timer periódico barato/sleep-safe; `localtime_r` do fuso local; sem acordar rádio/áudio. Ao vivo sem reiniciar.
- UI: toggle + descrição do horário; i18n 14 idiomas × 3 árvores + `tools/check-languages.py`.
- Não quebrar `[ui] theme` existente (0 Dark, 1 Light, 2 Metro) nem valores antigos.

### Aceite
- Dark escolhido + auto ligado: 18:30–06:30 Dark, 06:30–18:30 Light; Light idem; Metro ignora auto.
- Desligar auto restaura a escolha do usuário; trocar tema manual com auto ligado continua sensato e persiste.
- `make host` exit 0 sem warnings novos; `make target -j12` + check-abi glibc 2.22; `check-languages.py` OK; `git diff --check`; smoke host. Sem commit/push.

## Revisão 37 — Reabre ALT background opaco no R1 (2026-12-23)

**Status:** reportado após Rev 34 e primeiro fix: no estilo "alternativo" o fundo do álbum ainda aparece como cor opaca, não como o background blurred da tela de lyrics. Gate deve rever o fix anterior em `player.c` (`alt_backdrop_sync`, `lyrics_bg_forget`, `cover_img`/`lyrics_cover_pic`, z-order, clip, opacidade e panel de fundo) e identificar por que no R1 não aparece. Corrigir causa raiz com mínimo de mudança; manter Rev 33/34/35. Host/target/ABI/diff/smoke. Sem commit/push.

## Revisão 38 — Waveform sem capa + Alternate com bg opaco: capa nítida sobre backdrop blurred full-screen (2026-12-23)

**Status:** reportado pelo usuário após build. No layout **Waveform** (`PLAYER_LAYOUT_ALTERNATIVE`, `layout_alt_now`/`layout_wave_now`) o fix anterior (`alt_backdrop_sync`) trocou `cover_img` pelo `lyrics_cover_pic` (blur), então só aparece o fundo embaçado e some a capa comum do álbum. No **Alternativo/Studio** o fundo do álbum ainda aparece como cor opaca, não como background blurred da tela de lyrics. Pedido: Waveform deve mostrar a capa nítida sobre o backdrop blurred full-screen (igual lyrics); Studio idem.

Gate/causa provável:
- `alt_backdrop_sync()` em `src/gui/nowplaying/player.c:1652-1668`: quando `show`, faz `lv_image_set_src(cover_img, &lyrics_cover_pic.dsc)` e `alt_blur_shown=true` — não deve substituir a capa; o `cover_img` deve continuar exibindo `current_cover` (nítida) e o backdrop blurred tem de ficar atrás (ex.: bg image do `cover_panel` / layer de fundo full-screen acessível, sem cobrir a capa).
- Verificar `cover_panel` (tamanho/altura/z-order/bg_image_src/bg_opa), `lyrics_cover_pic`, `lyrics_bg_prepare()`, `cover_img`/`cover_next_img`, `studio_bg`/`studio_cover`, `lyrics_look()`, `player_ink_backdrop()` e transições de faixa/placeholder/Studio/Metro. Em ambos os layouts a capa nítida deve permanecer visível sobre o fundo blurred full-screen; remover `alt_blur_shown` ou adaptar para nunca trocar `cover_img` para blur.
- Preservar Rev 33/34/35/36/37, temas, 480x800/480x720, transições slide, placeholder sem capa.
- Verificar `make host` exit 0 sem warnings novos, `make target -j12` + `make check-abi` glibc 2.22, `git diff --check`, smoke host. Sem commit/push.

## Revisão 39 — Streaming YouTube Music trava constantemente + erro de cache (2026-12-23)

**Status:** reportado pelo usuário no R1 após build com YTM. Playback de streaming do YouTube Music trava/para constantemente; internet é rápida o bastante (não é só falta de banda). Às vezes aparece reclamação de problema de cache.

### Gate
- Fluxo de reprodução YTM: `src/gui/streaming/ytmpage.c` (play/prefetch), `src/system/streaming/ytmcache.c` (download em `Range`, `streamturn` único compartilhado, `pump_file`, prebuffer `YTM_STREAM_HEAD_BYTES`/`prebuffer_target`, worker `download_thread`, `growfile_announce/progress/finish`), `src/system/decode/growfile.c` (leitura de arquivo crescente, EOF falso, spans, finish), decoder/player (`device_state.c`, `audiosource`/decode) e `ytmdl.c` (download em paralelo).
- Cache: `ytmcache.c` (eviction `YTMCACHE_MAX_BYTES`, proteção de arquivos ativos/em uso, clear/sweep, sidecars, `.part`/markers, `cache_folder_failed`), `ytmpage.c` erros/toasts, `ytmsync.c`/críticas de cache. "Problema de cache" pode ser `cache_folder_failed` ou arquivo de cache removido/truncado durante reprodução, ou `growfile`/prefixo inconsistente.
- Causas prováveis a validar: falso EOF/underflow do `growfile` durante download lento/intervalos; timeout/retry de Range HTTP sem retomada; `streamturn` bloqueado por download/prefetch ou outro cliente de rede (Qobuz) parando a fila/feeder; download thread sem prioridade/esticando o prebuffer; prebuffer curto demais para a taxa real; eviction apagando o arquivo em reprodução (proteção por path/id incompleta, especialmente crescente/`downloading` ou após prefetch/próxima faixa); erro de cache tratado como fim da música; troca de faixa abandonando download cedo demais; concorrência entre worker da faixa atual e prefetch/download; lock/atomicidade de `growfile`/`streamturn`.
- Diagnóstico: instrumentar/rodar harness host simulando rede rápida e lenta (throttle/atraso/chunks), pular faixas, cache apertado, arquivo crescente; verificar logs/erros e se travamento é underrun (`audio` sem dados), decoder EOF prematuro, rede parada ou cache removido. Corrigir causa raiz com mínimo, sem sidecars (regra Rev 30), preservando tags embutidas, UI, retomada e limites.

### Aceite
- Streaming YTM toca contínuo em rede rápida com taxa acima da música; sem travas/paradas intermitentes e sem falso EOF; erros transitórios de rede/cache recuperam ou mostram erro claro sem matar reprodução; cache ativo/em reprodução nunca é apagado/sobrescrito por eviction/prefetch/outro worker.
- `make host` exit 0 sem warnings novos; `make target -j12` exit 0 + `make check-abi` glibc 2.22; `check-languages.py` OK se tocar i18n; `git diff --check`; smoke host. Sem commit/push.

## Revisão 40 — Brilho automático por horário, habilitável (2026-12-23)

**Status:** solicitado pelo usuário. Habilitável/togglável. Curva de brilho em 24h (percentual da escala do backlight):
- 19:00 → 06:00: cai linearmente de **15%** (19:00) até **1%** (06:00).
- 06:00 → 06:45: sobe linearmente de **1%** até **40%**.
- 06:45 → 08:00: sobe linearmente de **40%** até **100%**.
- 08:00 → 15:00: permanece **100%**.
- 15:00 → 19:00: cai linearmente de **100%** até **15%**.
- Fecha o ciclo em 19:00 = 15%. Brilho mínimo 1% (nunca 0).

### Escopo
- Novo setting booleano persistido (ex.: `[screen] brightness_auto`, default false) em Settings → Screen, perto do slider de brilho (`src/gui/settings/settings.c`, `settings_apply_*`/build page), com toggle e descrição dos horários; i18n 14 idiomas × 3 árvores + `tools/check-languages.py`.
- Aplicar ao vivo no backlight via `power_set_brightness()` (percentual → raw conforme `power_get_max_brightness()`, clamp mínimo 1 raw/1%), usando relógio local (`localtime_r`), atualização periódica barata/sleep-safe via timer LVGL em `main.c` (similar ao `theme_schedule_timer_cb`, não acordar áudio/rádio). Atualizar imediatamente ao habilitar/desabilitar e no boot.
- Preservar `[screen] brightness` manual: ao desligar o auto, restaurar o brilho manual salvo (ou o último ajuste manual). Ajuste manual do slider com auto ligado: salvar base e desligar auto (ou garantir comportamento coerente sem o auto sobrescrever o dedo); documentar.
- Não quebrar Rev 36 (tema auto), Rev 33-38, telas de carregamento/sleep/standby que usam backlight (respeitar `power.c`/sleep e brilho mínimo do sistema; não sobrescrever mudanças de standby).
- Teste host do cálculo da curva (todos os pontos/limites 06:00, 06:45, 08:00, 15:00, 19:00, meia-noite, interpolação) e toggle; `make host` exit 0 sem warnings novos; `make target -j12` + `make check-abi` glibc 2.22; `check-languages.py` OK; `git diff --check`; smoke host. Sem commit/push.

## Revisão 41 — Novas famílias de fonte: Roboto Condensed, IBM Plex Sans e IBM Plex Sans Condensed (2026-12-23)

**Status:** solicitado pelo usuário. Adicionar as famílias **Roboto Condensed**, **IBM Plex Sans** e **IBM Plex Sans Condensed** ao seletor de fontes (Settings → Appearance → Font), com os 4 pesos existentes (Regular/Medium/SemiBold/Bold) e fallback do mapa atual entre pesos e scripts.

### Escopo
- Novos IDs em `FONTS_FAMILY_*` (`src/gui/fonts/fonts.{c,h}`): adicionar 3 famílias (total 7) mantendo valores atuais 0..3 intactos; novas entradas em `FAMILY_FILES`, arquivos em `fonts.h`/comentários, pills em `appearance.c` (flex wrap já existe).
- Arquivos de fonte licença aberta (SIL OFL): Roboto Condensed (OFL/Apache? Roboto é Apache 2.0/OFL conforme versão; incluir licença correta do projeto oficial), IBM Plex Sans e IBM Plex Sans Condensed (OFL). Incluir Regular, Medium, SemiBold, Bold estáticos (TTF/OTF) + licenças nas **3 árvores**: `sonix-player/usr/resource/sonix/fonts`, `sonix-packer/assets/R1/usr/resource/sonix/fonts`, `sonix-packer/assets/R3PII/usr/resource/sonix/fonts`, e espelho host de assets se existir; sha256 idênticos. Nomes seguindo padrão atual (ex.: `roboto-condensed.ttf`, `roboto-condensed-medium.ttf`..., `ibm-plex-sans.ttf`..., `ibm-plex-sans-condensed.ttf`...).
- **Espaço:** rootfs atual já usa 45.314.048 de 47.185.920 B (folga 1,87 MiB no squashfs). Medir adição; se necessário, subsetar mantendo cobertura Latin/Greek/Cyrillic/acentuação e script fallback existente (`japanese/korean/thai/arabic/hebrew` continuam atrás); não estourar a partição. Se famílias não cobrirem scripts/CJK, preservar cadeia de fallback atual (considerar fallback base DEFAULT para glifos ausentes se necessário, sem regredir weights/métricas).
- Alinhar métricas (baseline/line height) como Roboto atual se o FreeType mostrar desalinhamento; testar bitmap/FreeType de Regular/Medium/SemiBold/Bold distintos e famílias distintas.
- i18n: 3 novas labels (`appearance_font_roboto_condensed`, `appearance_font_ibm_plex_sans`, `appearance_font_ibm_plex_sans_condensed`, valores iguais aos nomes próprios) em 14 idiomas × 3 árvores (42 INIs) + `tools/check-languages.py`. **Serializar edição de INIs com Rev 40** (não editar INIs enquanto coder de brightness estiver ativo).
- Preservar Rev 31 (pesos Medium/SemiBold), Rev 36-38, `[ui] font_family` valores existentes e fallback para default quando arquivo ausente.

### Aceite
- Seletor mostra as 3 novas famílias e aplica ao vivo; 4 pesos funcionam em cada uma com fallback; trocar entre famílias não trava/crasha; licenças presentes.
- `make host` exit 0 sem warnings novos; `make target -j12` + `check-abi` glibc 2.22; `check-languages.py` OK; `git diff --check`; smoke host; rootfs final ≤ 47.185.920 B. Sem commit/push.

## Revisão 42 — "Álbuns favoritos" do YouTube Music funcional (2026-12-23)

**Status:** reportado pelo usuário: a opção "Álbuns favoritos" do YTM diz que o YouTube não suporta. YouTube Data API v3 não tem endpoint de álbuns salvos (conta continua sem sync remoto de álbuns). Implementar favoritos de álbuns **locais no dispositivo**, persistidos, com UI/listagem funcional, sem mensagem "não suporta".

### Escopo
- Gate em `src/system/streaming/ytm.c` (`ytm_favorite_albums`, `ytm_favorite_add_album`, `ytm_favorite_remove_album`), `ytmsync.c`, `src/gui/streaming/ytmpage.c` (linhas ~400-450 ações, JOB_FAV_ALBUMS ~2106, menu/rows ~1800-2100) e persistência local (seguir padrão de armazenamento de playlists/config/arquivo no userdata; guardar id `MPREb_...`, título, artista, capa, ano, track_count/snippets para listar offline).
- Adicionar/remover álbum pelo menu/página do álbum guarda metadados localmente e atualiza a lista "Álbuns favoritos" na hora, sem depender de login/OAuth nem erro; abrir álbum/tocar continua normal; sobreviver reboot; lidar com álbum de resultado de busca/artista/playlist e com entradas antigas/duplicadas.
- Opcional usar APIs existentes para completar metadados ausentes; se offline, mostrar o que foi salvo. Não quebrar favoritos de faixas/artistas/playlists, cache YTM, Rev39, nem criar sidecars.
- Verificar host/target/ABI/diff/smoke e teste host de adicionar/listar/remover/persistir (sem commit/push).

## Revisão 43 — Mini-player: truncar em uma linha com elipse (2026-12-23)

**Status:** reportado pelo usuário: o mini-player minimizado "não tem truncation com elipsis de texto e quebra o texto para mais de uma linha".
- Gate em `src/gui/nowplaying/miniplayer.c:441-445` (`title_label`, `LV_LABEL_LONG_DOT`, largura `screen_w - margin*2 - btn_size - margin*2 - 8`, `lv_obj_align(...LV_ALIGN_LEFT_MID...)`), refresh em `:269`, tema/fonte custom em `:174`, `miniplayer_show`/layout. Garantir uma única linha: altura fixa de 1 linha ou `LV_LABEL_LONG_DOT` + `LV_SIZE_CONTENT` height / `lv_obj_set_height` de line_height, `max_height`/clip, sem wrap, elipse no fim; título com `\n`/texto longo, CJK/acentos, título custom font, 480x800/320x640, temas, não cortar o botão play nem o padding.
- Verificar `make host` 0 warnings novos, `make target -j12` + check-abi glibc 2.22, `git diff --check`, smoke host; teste host/medição com título longo. Sem commit/push.

## Revisão 44 — Baixar música pelo menu overflow (3 pontos) do tocador (2026-12-23)

**Status:** reportado pelo usuário: "Deveria ter uma opção de baixar a música à partir do overflow-menu de três pontos no tocador de música".
- Gate em `src/gui/nowplaying/player.c` (`more_btn_event_cb` ~6463-6481 → `trackmenu_open`), `trackmenu.c` (`build_player_menu`/`ITEMS` ~1965-2025; filtros por fonte/podcast), `ytmdl.{c,h}` (`ytmdl_enqueue_track`, `ytmdl_worker`, `ytmdl_track_path`), `ytmcache.c` (`ytmcache_track_id`/metadata/archived file) e `device_state`.
- Mostrar "Baixar" no overflow do tocador somente para faixa YTM tocando/streaming (não podcast/rádio/local; podcast tem menu próprio); reconstruir `ytm_track_t` completo do arquivo/cache atual (id textual/video id, título, artista, álbum, album_id, cover, duration, track_number, hires/bitrate se disponível) e enfileirar `ytmdl_enqueue_track`; evitar duplicar quando já baixando/baixado/na fila; feedback toast/estado; preservar Rev30 (tags embutidas, sem sidecars, caminho `Music/YouTube/...`, fila worker).
- i18n se novas chaves: 14 idiomas × 3 árvores + `tools/check-languages.py`; verificar host/target/ABI/diff/smoke e teste host do fluxo/reconstrução. Sem commit/push.

## Revisão 45 — Home text-only: itens bottom-up + carrossel esmaecido de capas no topo direito estilo Zune (2026-12-23)

**Status:** pedido do usuário. Só na **tela inicial** (`main_menu_screen`) quando `[ui] text_menu` está ligado; subpáginas do text menu mantêm o layout atual (heading gigante etc.).

### Escopo
- Alinhar os itens do menu principal **bottom-up** (âncora na parte inferior, ordem de leitura preservada), sem quebrar o scroll/seleção/toque nem o comportamento com `text_menu=0`.
- No **topo superior direito**, sobre o fundo esmaecido/heading, animação estilo Zune: poucas capas de álbuns (ex.: 3–5), bem esmaecidas (baixa opacidade), entrando lentamente da direita → esquerda e sumindo lentamente à esquerda, em loop suave; apenas na faixa superior, sem invadir a coluna dos itens nem o heading legível.
- Fonte das capas: álbuns da biblioteca via `coverloader_request_album_paths()` / `coverloader_take_album_paths()` e decodificação pequena (ver `screensavergrid.c`, `cover.h`); se não houver capas ou biblioteca vazia, não desenhar nada e não gastar CPU. Cache/cleanup ao sair da home ou desligar `text_menu`; respeitar `[ui] animations` (`motion_enabled()`), standby/low-power, temas Metro/Dark/Light e 480x800 + 320x640. Sem i18n novo.

### Gate / verificação
- `src/gui/shell/gridpage.c`, `src/gui/shell/main_menu.c`, `src/gui/nowplaying/coverloader.{c,h}` e `cover.h/c`.
- Verificar `make host` exit 0 sem warnings novos, `make target -j12` + `make check-abi` glibc 2.22, `git diff --check`, smoke host (text_menu=1 e 0), prova host da geometria bottom-up e do timer/carrossel sem vazamento; sem commit/push.

## Revisão 46 — Remover teclado landscape (2026-12-24)

**Status:** pedido do usuário: "Remova a função de teclado landscape, ela quebra o layout todo."

### Escopo
- Remover completamente a opção de teclado landscape introduzida na Rev 31 item 3: código em `sonix-player/src/gui/shell/keyboard.{c,h}` (`kb_host_set_landscape`, `kb_sync_landscape`, `keyboard_refresh_landscape`, rotação temporária e timers), toggle/row em `src/gui/settings/settings.c` (`kbl_land_toggle_cb`, `settings_keyboard_landscape`), config `[keyboard] landscape` e chave i18n `settings_keyboard_landscape` dos 14 idiomas × 3 árvores.
- NÃO tocar usos legítimos de landscape do GBA/GBA.
- Teclado volta ao comportamento portrait original; layout não quebra.
- Verificar host 0 warnings novos, target+ABI glibc 2.22, `tools/check-languages.py`, `git diff --check`, smoke host. Sem commit/push.

## Revisão 47 — YouTube Music offline: voltar sem erro de rede e não travar no player (2026-12-24)

**Status:** pedido do usuário: "No aplicativo do youtube, caso a rede tenha caído, me permita voltar para trás nas telas, sem mostrar o erro de que não está carregando por conta da rede. Ele não sai do player e fica preso na tela dele."

### Escopo
- Em `src/gui/streaming/ytmpage.c` (e `src/gui/shell/switcher.c` se necessário): quando a rede cai, o botão/gesto de voltar deve sempre voltar/navegar para trás (histórico local, tela anterior/home/player) sem disparar popup de erro de carregamento de rede e sem ficar preso; se a lista anterior depender de rede, cair para home/estado offline ou histórico local em vez de mostrar `result_error`/popup e retornar sem trocar tela.
- Garantir que sair do player/minimizar/voltar funcione offline (não ficar preso na tela do player).
- `busy_show`/job pendente não deve bloquear o back indefinidamente; cancelar/ignorar job de rede quando voltando.
- Preservar fluxos online e funcionalidades YTM (favoritos locais, cache/download).
- Verificar host 0 warnings novos, target+ABI glibc 2.22, `git diff --check`, smoke host; teste host com rede mockada/offline se possível. Sem commit/push.

## Revisão 48 — Início efetivo da Rev 24: visualizer (todos os modos), SimpleDark e iPod view (2026-12-24)

**Status:** usuário pediu "Voltemos ao Rev 26. Implementar o visualizer do sonix-visualizer, tema simple dark e ipod view." Itens restantes da Rev 24; decisões continuam valendo: visualizer todos os modos com gate, SimpleDark opção separada (default atual preservado), iPod view no More. Ref `/tmp/opencode/sonix-visualiser-ref` sparse; arquivos extraídos com `git -C /tmp/opencode/sonix-visualiser-ref show HEAD:<path>`.

Delegação:
- Visualizer: `visualiser.{c,h}`, `visualiser_audio.{c,h}`, hooks `audio.{c,h}`, staging `main.c`, menu `trackmenu.c`; modos ribbon/cassette/pulse/tunnel/sparks; sem tocar icons/theme/appearance/morepage/INIs/não editar INIs.
- SimpleDark: `theme.{c,h}`, `appearance.c`, `gridpage.c`, `topbar.c`, `icons.{c,h}` (31 SVGs simpledark + `ipod.svg` gerado como `icon_ipod` para o iPod depois); sem INIs.
- iPod view depois de SimpleDark (depende do ícone) e i18n serializado após os três.
Verificação por item: `make host` 0 warnings novos, `make target -j12` + `make check-abi` glibc 2.22, `git diff --check`, smoke host; depois build final + packer + SD.

## Revisão 49 — Freeze ao selecionar SimpleDark (2026-12-24)

**Status:** reportado pelo usuário no device: "ele parece ter travado ao escolher a opção SimpleDark". Investigar e corrigir causa raiz (host repro/GDB/ASan/smoke + device-ready).

Gate: `src/gui/shell/theme.{c,h}` (`THEME_MODE_SIMPLE_DARK`, `theme_set_mode`, `refresh_all`, `apply_palette`), `src/gui/settings/appearance.c` (`pick_cb`, `refresh_buttons`, `btn_simple_dark`), `src/gui/shell/gridpage.c` (`simple_dark_mode`, `grid_gap_now`, `simple_dark_padding`, `simple_dark_apply`/relayout/flex, radii), `src/gui/shell/topbar.c`, `src/gui/shell/icons.{c,h}` (ícones `simpledark-*`/`home-*`/`icon_ipod`, descritores/dados ~2.4MB). Suspeitas: loop/recursão de relayout/eventos ao trocar tema, redraw/caminhada pesada, uso de `theme_set_radius`/`lv_obj_set_size` em callback causando re-trigger, ícone/descritor inválido ou decode pesado, deadlock/config; reproduzir ao vivo no host (selecionar SimpleDark via UI/harness) medindo CPU/backtrace.

Critério: selecionar SimpleDark aplica tema/grade/ícones sem travar, alterna ida e volta Dark/Light/Metro/SimpleDark, persiste `[ui] theme=3`, 480x800 e 320x640, preserva Rev48 visualizer/SimpleDark/iPod e demais. Verificar host/target/ABI glibc 2.22/diff/smoke; sem commit/push.

## Revisão 50 — SimpleDark: grade quebrada (Settings inalcançável) e ícones Metro (2026-12-24)

**Status:** reportado no device: grade SimpleDark quebrava para uma coluna à esquerda e escondia Settings; com estilo de ícones Metro, ícones brancos Metro apareciam no lugar dos coloridos SimpleDark.

- Causa raiz: `track_extent()` em `src/gui/shell/gridpage.c` ignorava os gaps (480px: 2×220 + gap 20 > 440 úteis), fazendo o flex quebrar; `simple_icons[]` era indexado só pelos ponteiros originais, então entradas com `icon_menu_metro_*` não casavam no mapeamento SimpleDark.
- Correção: `track_extent()` subtrai `(tracks - 1) * gap` antes de distribuir e os chamadores passam o gap ativo; tabela/mapeamento de ícones cobre original + Metro mantendo SimpleDark colorido em ambos os estilos, preservando Dark/Light/Metro.
- Arquivos: `src/gui/shell/gridpage.c`, `tools/test_home_text.c` (cobertura SimpleDark 480x800 e 320x640, 6 tiles 2x3 dentro da grade, Settings alcançável, seleção de ícones sob estilo Metro).
- Verificação: `make host`, `make test-home-text` (789 checks, 0 falhas), `make target`, `make check-abi` (glibc 2.22), screenshot host corrigido 2x3 com os seis tiles, `git diff --check` limpo.
- Pack com `sonix_firmware_packer.sh --strip-debug-tools`: `r1.upt` 47.941.632 B sha256 `554e1d4e931e6e6e2c1073eb137d67a6efe8e15e4e3f74570ed47c8650a376f1`; `sonix_player` 15.728.444 B sha256 `98f081a4ef1a83ba7853b5593298242c2dbc20d75adb9f499a0d8d2c0cf30bfe`; copiados e verificados por sha256 em `/run/media/lucas/HiBy`. Sem commit.

## Revisão 51 — SimpleDark: inset à esquerda nas legendas dos tiles (2026-12-24)

**Status:** texto das legendas muito colado ao canto inferior esquerdo dos tiles no SimpleDark.

- Adicionado `SIMPLE_DARK_CAPTION_INSET 6` em `src/gui/shell/gridpage.c`; `pad_left` de 6 px aplicado só às legendas de tiles quando SimpleDark está ativo. Outros temas e ajuste de ícones inalterados.
- Cobertura de regressão em `tools/test_home_text.c`: inset presente nos 6 tiles SimpleDark e ausente fora do SimpleDark.
- Verificação: `make host`, `make test-home-text` (813 checks, 0 falhas), `make target`, `make check-abi` (glibc 2.22), `git diff --check` limpo.
- Pack: `r1.upt` 47.941.632 B sha256 `243413d781f6ae65e3529ba9a17f15bac99525592b4cb6e31fac3f8a2a4d5727`; `sonix_player` 15.728.444 B sha256 `5ea5e960b9c0fd842f6ce23b9932aae3043f5e9fbe1297a8b0b7a11ef17b0381`; copiados e verificados por sha256 em `/run/media/lucas/HiBy`. Sem commit.

## Revisão 52 — Porte seletivo Rage-os (6 features com toggles) + seletor pré-boot Sonix OS/Rockbox (2026-12-24)

### Decisão de base
- Manter o fork atual (`Tartarus6/sonix-player` v1.3.4, commit `04680a1` + 139 commits, HEAD `30be934`) e fazer porte **seletivo** do Rage-os (`hkhrithik007/sonix-playerR1`, branch `Rage-os`, commit `b48d460`, base comum `a780280`), sem rebase completo. Refs locais: `/tmp/opencode/Rage-os` e `/tmp/opencode/sonix-playerR1`.
- Levantamento: Rage tem 433 arquivos alterados vs base; 130 sobrepõem os nossos 226; não possui nosso YTM/GBA/SimpleDark/escala de brilho. Não importar regressões nem substituir árvore.

### 6 features com toggles independentes
- **Visualizer**, **Home screen**, **Quick Settings**, **iPod mode**, **Now Playing layout** e **mini-player**.
- Cada toggle persistido em `/usr/data/device_config.ini` (seção/config existente no projeto; default off). Todos off = Sonix OS original.
- Ação **“Restaurar padrões Sonix OS”** desliga todos os toggles e volta ao comportamento original.
- Mapear cada feature antes de codar; pular partes já implementadas no fork; sem dependências pesadas; mudanças reversíveis e isoladas.

### Seletor pré-boot Sonix OS/Rockbox
- Mostrar somente se `/mnt/sd_0/.rockbox` existir; sem Rockbox, boot direto no Sonix OS.
- Opções `Sonix OS` e `Rockbox`; Volume+/Volume− navega, Power confirma; toque simples se viável.
- Timeout de 5 s escolhe a última escolha salva ou Sonix OS.
- Antes de iniciar Rockbox, liberar framebuffer/input/áudio.
- Não alterar kernel/bootloader; usar fluxo do packer/launcher/scripts stock (ex.: hook em `S92_03_start_music_player`), sem `docker/build.sh`; referência workflow `.github/workflows/rage-os-beta.yml`.

### Recursos, i18n e regras
- Mudanças de resource nas 3 árvores: `sonix-player/usr/resource/sonix`, `sonix-packer/assets/R1/...`, `sonix-packer/assets/R3PII/...`.
- i18n: 14 idiomas × 3 árvores + `tools/check-languages.py`.
- Tags YTM embutidas, sem sidecars; sem teclado landscape (manter landscape legítimo GBA).

### Fases e referências
1. **Fase 1 — mapeamento (concluído):** comparar Rage vs base/fork, listar features e pontos de código.
2. **Fase 2 — toggles + porte seletivo:** implementar os 6 toggles e adaptar somente o necessário do Rage.
3. **Fase 3 — seletor pré-boot:** detecção `.rockbox`, UI/controles/timeout e handoff limpo para Rockbox.
4. **Fase 4 — validação/pack/SD:** builds, testes, pack e verificação no SD.
- Pontos de código de referência: GUI `src/gui/shell/gui.c:585`; settings `src/system/core/config.{c,h}`; áudio `src/system/audio/audio.c:2310-2330`; launcher/packer.

### Validação / aceite
- `make host`, `make target`, `make check-abi` (glibc 2.22), `tools/check-languages.py` se houver i18n, `git diff --check`.
- Empacotar `r1.upt` e copiar para SD com sha256 verificado.
- Relatório final: arquivos alterados, limitações/conflitos, comandos exatos e se o teste precisa de binário dev na SD (`/usr/data/copy-from-sd0`) ou reflash completo `r1.upt`.
- Todos off = Sonix OS original; cada toggle liga/desliga isoladamente; preferências sobrevivem reboot; sem crash/vazamento; 480x800 e 320x640. Sem commit/push.

### Status Rev52 (2026-12-24)
- **Fase 2 (concluída):** `rageos.{c,h}` + Telas/Ajustes; 6 toggles em `device_config.ini` `[rageos]` (default off), ação “Restaurar padrões Sonix OS”; i18n 14 idiomas nas 3 árvores; `test-rageos` 209 checks, `test-home-text` 845 (480x800 e 320x640), `test-quickpanel-art` 505.
- **Fase 3 (concluída):** `sonix-player/src/system/device/preboot.{c,h}` + `tools/test_preboot.c` + target `test-preboot` (58 checks). Em `main.c`, depois de `config_init`/chargescreen/factoryreset e antes de LVGL/input/áudio: monta SD via `storage_mount_card_early()`, só mostra menu se `/mnt/sd_0/.rockbox` existir; Volume+/Volume− navega (wrap), Power confirma, toque simples nas linhas, timeout 5 s volta à última escolha salva (`[preboot] last_choice=sonix|rockbox`, default Sonix OS). Antes do Rockbox: fecha fb/input/FreeType (áudio ainda não iniciado), copia `rockbox.r1`/`rockbox.r3proii` para `/tmp`, `bt_suspend` se existir, exec com `LD_LIBRARY_PATH=/mnt/sd_0/.rockbox`; falha de cópia/exec cai no Sonix OS. Sem alterar kernel/bootloader; usa binário/launcher stock. Limitações: UI em inglês e depende de FreeType/fontes do resource (sem fonte, texto não desenha); só reconhece `.rockbox` no cartão já montável; timeout não mostra contagem.
- **Fase 4 (parcial):** validação completa abaixo OK; `r1.upt` empacotado; **cópia SD pendente**, `/dev/sda` HiBy não montado (`findmnt` sem linha HiBy; não tocar `/dev/sda1`/`/dev/sda2`).
- **Arquivos alterados/novos na Rev52:** `sonix-player/src/gui/settings/rageos.{c,h}`, `sonix-player/src/system/device/preboot.{c,h}`, `sonix-player/src/system/device/system.{c,h}`, `sonix-player/src/main.c`, `sonix-player/Makefile`, `sonix-player/tools/test_preboot.c`, `test_rageos.c`, `test_home_text.c`, `test_quickpanel_art.c`, features em `src/gui/**`, INIs R1/R3PII, `PLAN.md`. (Mantidas as alterações não commitadas Rev50/51/52; sem commit/push.)
- **Validação executada (2026-12-24):** `make host -j12` OK; `make test-preboot` 58/0; `make test-rageos` 209/0; `make test-home-text` 845/0; `make test-quickpanel-art` 505 OK; `make target -j12` OK; `make check-abi` OK (glibc 2.22); `git diff --check` OK; `python3 tools/check-languages.py` OK (R1/R3PII 1418 chaves, host 14 arquivos espelhando R1). Todos off = Sonix OS original.
- **Pack (`--strip-debug-tools`):** `sonix-packer/r1.upt` 47.953.920 B, sha256 `b04a825b0d15f5e27c8769b049d3c0155ab3fd82fed2f63260bdd1f4d85168dc`; `sonix-packer/sonix_player` 15.739.704 B, sha256 `f6ff3e6f05bc956905bfa7508f187efc69d206a940d7c0c9c3aa195e91ca9f9e`; `sonix-packer/sonix_launch` 1.952 B, sha256 `7da1c42624d3d3dcc7229af000d7f0a37fe939de1f0cc5918b7e5bb0bc814785`; rootfs.squashfs 44.593.152 B (limite 47.185.920 B); `build_version dev-30be934-dirty-241220262120`. Packer avisou que `sonix_player.sh` tem 0 linhas exatas `/usr/bin/sonix_player` (linha indentada) e não instalou `sonix_launch`; fluxo stock script continua executando o player e rebootando após saída.
- **Teste no dispositivo:** requer reflash completo de `r1.upt` (o seletor está no binário `sonix_player` empacotado); alternativa dev `copy-from-sd0` via `/mnt/sd_0/sonix_player` também carrega o binário novo, sem depender de `r1.upt` se o flag já estiver habilitado. SD ainda não copiado.
