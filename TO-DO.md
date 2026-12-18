# TO-DO — Revisões 7 a 12

Fonte: `PLAN.md` linhas 269-503. Não editar `PLAN.md`.

## Revisão 7 — Sleep no Now Playing e atalhos artista/álbum

- **Objetivo:** adicionar Sleep no menu Now Playing (timer de música, reutilizando `sleeptimer`); completar atalhos "Go to artist" e preservar "Show album".
- **Status:** concluída
- **Arquivos-alvo:** `src/system/playback/sleeptimer.c/.h`, `src/gui/nowplaying/trackmenu.c`, `src/gui/settings/musicsettings.c`, `player.c`, `medialist.c`, `tools/check-languages.py`, INIs 14 idiomas × R1/R3PII + mirror host.
- **Commits:** `d56e3f0`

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

## Revisão 8 — Screensaver de grade de capas com animação 3D/pan

- **Objetivo:** screensaver opcional com grid de capas, flip pseudo-3D aleatório e pan lento contínuo; modos configuráveis: só carregando (default), sempre após 10 s de inatividade, nunca.
- **Status:** concluída no host; device pendente
- **Arquivos-alvo:** `src/gui/settings/screensavergrid.c/.h`, `src/gui/settings/settings.c`, `screensaver.c`, `src/gui/nowplaying/coverloader.c`, `tools/check-languages.py`, INIs 14 idiomas × R1/R3PII + mirror host.
- **Commits:** `330e899`, `f7d74f5`, `fadb08a`
- **Resultado (R13, pedido @197):** decisão de config: nova chave `[screen] screensaver_covers_mode` inteira: 0 nunca, 1 só carregando (default), 2 sempre após 10 s de inatividade (usa `GRID_IDLE_MS` existente, sem timer paralelo). Compatibilidade com o bool legado `[screen] screensaver_covers` quando a chave nova falta: true→1, false→0; `screensavergrid_set_mode()` grava ambas. Modo sempre não segura a tela: usa `power_get_input_idle_ms()` e deixa `[power] screen_off_seconds`/standby normais rodarem; ao dormir `screensaver_prepare()` chama `screensavergrid_on_screen_off()` (antes do early return), limpa tiles e esconde o overlay; `tick_timer` fica pausado por `power_pause_in_standby()` no screen-off/standby. Overlays existentes + `timeset_is_open()` bloqueiam/escondem; modo 70 ms só com overlay visível, 250 ms oculto (sem timer de animação paralelo). UI Settings ▸ Screen: switch (off = nunca) + pills "Só carregando"/"Sempre", nota atualizada, 14 idiomas × R1/R3PII + mirror host. Corrigido deadlock pré-existente da R8 em `coverloader.c` `run_album_job()` (relockava mutex já mantido pelo worker; agora libera durante `library_for_each`, como `run_dual_job`). Evidência GDB host (configs em `/tmp/opencode/r13`): default `mode=1 enabled=1`; legado `screensaver_covers=0` → `mode=0 enabled=0`; legado `=1` → `mode=1`; modo 2 charger=0: oculto `period=250` → idle 11 s mostra `visible=1 charger=0 period=70` → idle 16 s com `screen_off_seconds=15` `screen=0 visible=0 period=250 paused=1` → wake `screen=1 visible=0 period=250 paused=0`; quickpanel aberto → `visible=0 period=250`; `set_mode(0)` → `visible=0`; modo 1 charger=0 não mostra, charger hook true → `visible=1 period=70`, desconecta → `visible=0 period=250`. Run real 18 s (sempre + screen_off 15 s): `power: screen off after 15020 ms without input (timeout 15000 ms)`, sem watchdog. Screensaver Album preservado: screen-off com `screensaver=1` → `saver_visible=1 grid_visible=0 paused=1`; wake → `saver_visible=1 grid_visible=0`. Gates: `make host -j$(nproc)` exit 0 sem warnings; smoke exit 124; `check-languages.py` OK (`1321 keys`, `runtime UI keys: 918`, mirror 14 files R1); `test-backdrop-ink` OK; `test-backdrop-alignment` 483/483; `git diff --check` limpo; `clock_is_set=1`.

### Critérios de aceite

- [ ] Opção "Grade de capas" em Settings ▸ Display persiste default ligada e pode ser desligada; largura em colunas configurável (2–5, clamp) e aplicada ao vivo; textos nos 14 idiomas.
- [ ] Quando habilitado e com carregador conectado em uso, o overlay aparece com grid quadrado de capas; em bateria ou com carregador desconectado nunca aparece; toque/tecla dispensa e volta à tela anterior.
- [ ] Capas carregam assíncronas da biblioteca, trocam lentamente com flip pseudo-3D aleatório e o grid todo faz pan lento aleatório contínuo sem saltos/bordas vazias; RNG reproduzível em teste.
- [ ] Sem crash/leak ao abrir/fechar repetidamente; sem regressão dos screensavers existentes (`Album`/`Images`), wake/standby, player/quickpanel, GB/GBC/GBA; não decodifica capa na thread GUI nem aloca por frame.
- [ ] `make host -j$(nproc)` exit 0 sem warnings novos; smoke headless exit 124; `python3 tools/check-languages.py` OK; `git diff --check`; commits no branch atual sem push; não tocar `/home/lucas/Projetos/hiby-sonix-ytm`.

### Pendências VERIFICAR

- API pública exata de "carregador conectado" (`power`/bateria; limite de carga/DAC em uso) e condição "enquanto em uso": decisão host = `GRID_IDLE_MS` 10 s existente + `[power] screen_off_seconds`/standby normais; validar no device R1/R3PII.
- APIs de enumeração de álbuns/capas e reutilização de thumbnails do cache/DB sem decodificar na GUI; custo de memória de um pool de capas 128–192 px no R1.
- Custo real de transforms/imagens LVGL no X1600 (sem GPU) para pan + flips simultâneos; FPS/colunas viáveis no R1; possibilidade de usar canvas/image cache.
- Lista de overlays que devem pausar/ocultar o screensaver (quickpanel, volume, menu, GBA/GB, player) e comportamento ao rotacionar tela.
- Se versos/backface deve ser capa espelhada, placeholder ou cor neutra; direção/velocidade/duração iniciais após teste visual.
- Device R1/R3PII: validar os três modos (default só carregando, sempre após 10 s sem impedir screen-off/standby, nunca), hide ao dormir/standby/lock/overlays, toque/tecla/desconexão e textos dos 14 idiomas; verificar custo real de CPU/memória do grid visível.

## Revisão 9 — Mini-player persistente ao minimizar o Now Playing

- **Objetivo:** mini-player fixo na base da visão anterior ao minimizar Now Playing (capa borrada, título à esquerda, play/pause à direita); gestos coerentes (baixo minimiza, cima restaura).
- **Status:** concluída
- **Arquivos-alvo:** `miniplayer.c/.h`, `player.c/.h`, `cover.c`, `sheets`/`switcher`, páginas com inset inferior (home, gridpage, medialist, fila, busca, Settings, streaming), `tools/check-languages.py`.
- **Commits:** `5c991e1`, `d60f7c9`, `d459b79`, `5eaf158`, `1351877`, `2cfee5e`, `bc57ff2`
- **Resultado:** swipe para baixo minimiza e mostra o mini-player também com `player_swipe_gestures` desligado (default do host sem `SONIX_CONFIG`, caso do stinkpad); swipe horizontal legado preservado quando desligado e troca de faixa quando ligado; verificado em GDB host nos modos ON/OFF, layouts 0–3 e painéis 480x800/720x1280, `make host`, smoke headless e `git diff --check`.
- **Reabertura (`5eaf158`):** com gestos ON o harness GDB via `miniplayer_is_visible=1`, mas a barra ficava invisível: painel criado primeiro em `lv_layer_top()` ficava sob qualquer overlay full-screen criado depois (painel de welcome, véu de quickpanel/modal), que o cobria mesmo com `visible=1`. `show_panel()` agora faz `lv_obj_move_foreground(panel)` ao mostrar. Captura real no host (`display_capture_frame`/`png_write_rgb565`) confirma barra visível com welcome ainda aberto e em grid/home, files, medialist, settings, search, fila, chapters, rádio e audiobook; ON via swipe-down e OFF via close; 480x720/480x800/720x1280; quickpanel oculta e restaura. `make host` exit 0, smoke headless exit 124, `git diff --check` limpo. Rebuild do stinkpad necessário para validar no device.
- **Causa-raiz da reabertura:** o bloqueio real não era z-order, mas `onboarding_open()` em `miniplayer.c`: usava `language_needed()/timeset_needed()` ("pergunta nunca respondida"), não visibilidade do painel. No host sem `SONIX_CONFIG` (config default) o relógio nunca fica "set" (sem RTC), e no device sem backup de energia pode ficar unset a sessão toda: `blocked()` hidratava a barra para sempre mesmo após dispensar o painel de relógio. Evidência artificial anterior forçava `clock_set_flag=1`/`configured=true` via config/GDB. Reprodução fiel no binário recém-buildado: config com `language=English` sem `clock configured`, faixa carregada, `player_sheet_open(0)`, swipe real via `SDL_PushEvent` (DOWN 240,240→240,660) com event loop rodando: antes `END sheet=0 vis=0 hidden=1 my=800`, depois `END sheet=0 vis=1 hidden=0 my=721` (target=721, painel 15,721 450x64). Pixels `display_capture_frame` na faixa y721-785: antes sem ícone azul de play `(49,134,231)`; depois 264 px desse azul + título branco → barra realmente desenhada. `onboarding_open()` agora só checa `timeset_is_open()` (painel realmente visível); ON/OFF, overlays/GBA/standby preservados. `make host` exit 0, smoke headless exit 124, `git diff --check` limpo. Verificação visual no host possível (captura SDL); device pendente.
- **Ajuste de base/overlays (`1351877`):** barra agora ancorada no rodapé, não flutuante: `MINI_HEIGHT 64→72` (+8 px ≈ +12,5%, alvo de toque mais confortável para título/play e ainda compacto: 9–10% da altura de 800/720), painel em `x=0`, largura total `screen_w`, `y=screen_h-72`, raio 0, sem margens/gaps laterais ou inferiores; `miniplayer_inset_h()` passou a 72 (sem `margin*2`), mantendo capa borrada, título, só play/pause, tap e swipes. `blocked()` passou a esconder também em: telas do menu do tocador (`queue_screen`, `details_screen`, `sleep_screen`), Settings do tocador (`musicsettings_screen`) e subpáginas (EQ/PEQ, MSEB, fade, playback), `timeset_is_open()`, volume (`volume_overlay_is_visible()` novo em `volume_overlay.h/.c`), além de player sheet, quickpanel, popover/menu Now Playing, confirm, popup, modal, powermenu, screensaver/grade, tela apagada/standby (`power_screen_is_on`), GB (`gearboy_running()`/`gearboyplay_screen`, já cobertos antes) e telas cheias já cobertas. **Correção GBA (`2cfee5e`):** antes só GB estava coberto; `gbaplay_screen` deixava a barra visível. `blocked()` agora inclui `gba_running()` e `gbaplay_screen`; `gearboysettings_screen` cobre settings in-game GB/GBA (o menu in-game fica em `gbaplay_screen`). Evidência GDB host: 480x800 `panel x=0 y=728 w=480 h=72 bottom=800 right=480 radius=0 inset=72 target=728`; captura `display_capture_frame` (`/tmp/opencode/r13b_mini.png`): linha y727 `(33,36,33)` → y728..799 `(49,48,49)`, inclusive cantos `(0,799)` e `(479,799)`, sem vão arredondado. 480x720 `panel x=0 y=648 w=480 h=72 bottom=720`; captura y647 `(33,36,33)` → y648..719 `(49,48,49)`. Oculto→restaurado em: Now Playing sheet, quickpanel, popover do track menu, `musicsettings_screen`, equalizer/PEQ, MSEB, sleep screen, queue, details, GB (`gearboyplay_screen`), timeset, volume overlay, powermenu, confirm, modal, popup, power off/standby; restaurado com vis=1 nos fechamentos testados. GBA após `2cfee5e`: `switch_screen(gbaplay_screen)` → `vis=0 hidden=1`, fechar → `vis=1`; `gearboysettings_screen` → `vis=0 hidden=1`, fechar → `vis=1`; `gearboyplay_screen` (GB) → `vis=0 hidden=1`, fechar → `vis=1`; `gba_running=1` → `vis=0 hidden=1`, `=0` → `vis=1`. Gates: `make host -j$(nproc)` exit 0 sem warnings novos; smoke headless exit 124; `git diff --check` limpo; INIs não tocados.
- **Correção de escopo @224 (`bc57ff2`):** causa raiz: abrir o menu/configurações do Now Playing chama `player_sheet_close(false)` (ex.: `open_settings_cb`), então `player_sheet_is_open()` ficava false e a regra antiga (`has_track && !blocked()`) mostrava o mini-player como efeito da navegação, não de minimizar. Introduzido estado explícito `sheet_minimized` em `player.c` (`player_sheet_is_minimized()` / `player_sheet_minimize()` em `player.h`), setado só nos caminhos deliberados (swipe baixo em `player_sheet_close_down()`, arraste legado para fechar em `sheet_drag_cb()`, back/close em `switcher.c:back_btn_cb`) e limpo em `player_sheet_open()`; `miniplayer_refresh()` agora exige `player_sheet_is_minimized()`. Overlays reais do jogador mantidos (`blocked()`: menu/popover, settings/EQ/PEQ/MSEB, sleep/timeset, quickpanel, volume, fila/detalhes/menu, powermenu/standby, GBA/GB já commitados; sem trabalho novo de GBA). GDB host 480x800 com swipe/tap reais via `SDL_PushEvent`: `never_minimized` → `vis=0 hidden=1`; player aberto/menu popover aberto → `vis=0`; menu fechado sem minimizar → `vis=0 hidden=1`; settings aberto pelo menu (`player_sheet_close(0)` + `switch_screen(musicsettings_screen)`) → `vis=0`; settings fechado sem minimizar → `min=0 vis=0 hidden=1`; swipe para baixo → `sheet=0 min=1 vis=1 hidden=0 x=0 y=728 w=480 h=72` (captura `r224_mini.png`: y727=(33,36,33)→y728=(49,48,49), canto y799=(49,48,49)); aberto minimizado: quickpanel/volume/settings → `vis=0 hidden=1`, fechados → `vis=1`; tap no mini-player → `sheet=1 min=0 vis=0 hidden=1`; back/close do player → `sheet=0 min=1 vis=1 hidden=0 y=728`; swipe para cima no mini-player → `sheet=1 min=0 vis=0 hidden=1`. Gates: `make host -j$(nproc)` exit 0 sem warnings novos; smoke headless exit 124; `git diff --check` limpo. Device R1/R3PII em Pendências VERIFICAR.
- **Binários locais (`sonix_player_host`):** 3 cópias — `Projetos/sonix-player/sonix-player/` (39889984 B, rebuild 20:40), `sync-conflict-20261216-123826-JOESAZJ` (39604704 B, 12:31, antigo), `/home/lucas/sonix-player-gba-worktree/sonix-player/` (42441240 B, 20:32, branch `gba-gpsp-skeleton`@7a6b65d **sem `miniplayer.c`** — se o usuário rodou esse, nunca houve mini-player). Confirmar qual foi executado.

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
- Device R1/R3PII: validar o mini-player colado no rodapé (altura 72, largura total, raio 0, sem vão) e o inset das listas; confirmar ocultação/restauração nos overlays reais (settings do tocador/equalizer/MSEB, track menu/sleep, quickpanel, volume, Now Playing, modal/popup/confirm/powermenu, standby/tela apagada, GB e GBA com menu/settings in-game).
- Animação vertical de abrir/fechar no modo gestos vs animação slide existente do sheet; strings de acessibilidade necessárias (se houver, 14 idiomas × R1/R3PII + mirror host).

## Revisão 10 — Contraste adaptativo do foreground do Now Playing

- **Objetivo:** detectar luminância do backdrop exibido e alternar ícones/textos do Now Playing entre preto e branco por maior contraste WCAG, sem alterar tema global.
- **Status:** concluída
- **Arquivos-alvo:** `cover.c/.h`, `player.c/.h` (`apply_backdrop_dim`, `player_refresh_backdrop`, `apply_cover_result`), layouts do Now Playing.
- **Commits:** `37345d8`, `637cd9c`, `a5e93dc`
- **Resultado:** `cover_image_luminance`/`cover_ink_for_luminance`/`cover_secondary_ink_for_luminance` (média WCAG pós-blur+dim, cacheada em `cover_image_t`); tokens `player_ink`/`player_ink_secondary` ao vivo em Standard/Waveform/Studio/lyrics, acento preservado, fallback tema/Metro sem backdrop. GDB host 480x800 e 480x720: capa clara brilho 100 → preto (`L=0.8400`), escura → branco (`L=0.0033`), média brilho 100 → preto (`L=0.2124`, maior contraste 5.25); atualização ao vivo em brilho 100/42/100, layout Standard/Studio/Metro, tema e troca de capa clara→escura. Harness `make test-backdrop-ink` OK em 480x800/480x720 (bloco e tela cheia, brilho 0/42/100). `make host` exit 0 sem warnings; smoke headless exit 124; `git diff --check` limpo. Secundário cai para o ink primário quando o cinza ficaria <4.5:1 (ex.: L=0.121: 3.67→6.14; L=0.203: 3.05→5.06) e mantém hierarquia onde seguro (L=0.863: 10.99; L=0.003: 11.77). Exceção documentada: acento preservado pode ficar <3:1 em fundo médio (L≈0.16–0.21, contraste 1.00–1.33), medido pelo harness.

### Critérios de aceite

- [x] Helper de luminância efetiva do backdrop + escolha preto/branco; testes unitários/GDB com capas sintéticas claras/escuras/médias e brilho 0/42/100.
- [x] Aplicar tokens de foreground ao vivo no Now Playing (todos os layouts e R1/R3PII), sem mudar tema global; atualizar em troca de capa/brilho/tema/layout; manter destaque de acento legível.
- [x] Verificar `make host -j$(nproc)` exit 0 sem warnings novos, smoke headless exit 124, `git diff --check`, GDB/frame em capa clara com brilho máximo (foreground preto) e escura (branco), sem regressão de blur/backdrop/acento/Metro; sem push, não tocar `/home/lucas/Projetos/hiby-sonix-ytm`.

### Pendências VERIFICAR

- Onde a luminância do backdrop pós-blur/pós-dim fica disponível com menor custo (`cover.c` worker vs amostragem no GUI) e se o brilho altera pixels ou só o desenho; API exata de estilo/recolor dos widgets do player em cada layout.
- Se `lyrics`/`Studio`/`Metro` usam o mesmo backdrop e como tratar o painel de letras e controles com cores fixas existentes.
- Validar no R1/R3PII real (host verificado): texto/preto-branco em todos os layouts, chevron sobre capa/backdrop, painel de letras e contraste do acento (slider/knob/play) em capa média.

## Revisão 11 — Auditoria de localização (raw keys na UI GBA/emulador)

- **Objetivo:** nenhuma chave `tr()`/label crua na UI do emulador em nenhum dos 14 idiomas, R1/R3PII e mirror host.
- **Status:** concluída no host (validação visual em R1/R3PII real e confirmação local do stinkpad pendentes)
- **Arquivos-alvo:** `src/gui/{gba,gearboy,shell,settings}`, `tools/check-languages.py`, 28 INIs tracked (`sonix-packer/assets/{R1,R3PII}/usr/resource/sonix/language/*.ini`), mirror host `sonix-player/usr/resource/sonix/language/*.ini`.
- **Commits:** `eedb925`, `118ae8e`, `644bb23`
- **Resultado:** auditoria estática de 914 chaves de UI (tr direto/expressão, `make_view_choice`, arrays/tabelas `settingsrow_*`, `menu_row`, `gui_notify_popup`, `TIMEZONES`/`SCREEN_OFF`/`AUTO_OFF`, `KEYMAP_ACTION_NAMES`, `mseb_band_name`, `TILES`) × 14 línguas × R1/R3PII + host: todas presentes, não vazias, sem placeholder divergente e sem valor igual à chave; as chaves reportadas (`gearboy_gba`, `gba_empty_note`, `gba_settings`, `gba_shader_*`, `gba_orientation*`) já existiam nos 28 INIs atuais (raw key em runtime aponta runtime/binário desatualizado). Restauradas nos 28 INIs as chaves legadas removidas em `6117fe1` (`gba`, `gba_start_failed`, `gba_starting_the_game`, `gba_create_save_state`, `gba_load_save_state`, `gba_quit_the_game`, `gba_state_save_failed`, `gba_no_saved_state`, `Pixel perfect`, `GBC`, `GBC Dot matrix`, `GB Dot matrix`) para downgrade; ajustadas notas PT (`gearboy_empty_note`, `gearboy_empty_gb_note`, `gearboy_no_saved_state`, pasta/cartão SD). `check-languages.py` agora acusa chave ausente/vazia/igual à chave, valida mirror host byte-idêntico ao R1 e resolve as 914 chaves de UI nas 14 línguas: OK nos dois devices (`1317 keys`, `runtime UI keys: 914 ...`, `[host] 14 files mirror R1`). Runtime host headless com `SONIX_CONFIG` alternando Português BR/English/Japanese carregou os 3 INIs (`lang: Português BR/English/Japanese, 1317 texts`); resolução das chaves verificada pela auditoria estática das 14 línguas. `make host -j$(nproc)` exit 0, 0 warnings; smoke headless exit 124 (log `lang: English, 1317 texts`); `git diff --check` limpo; stinkpad: sync/rebuild relatados como realizados nesta sessão, não verificável localmente (confirmação do usuário pendente). Sem push; `/home/lucas/Projetos/hiby-sonix-ytm` intocado.

### Critérios de aceite

- [x] Nenhuma chave crua (`*_*`) visível na UI do emulador/menu/configurações em Português BR, English e demais 14 idiomas testados (auditoria estática das 14 línguas + runtime host PT/EN/JA).
- [x] `check-languages.py` acusa ausência/vazio/chave-como-valor e passa OK em R1/R3PII após correções.
- [ ] 28 INIs tracked + mirror host atualizados e sincronizados no stinkpad; build/execução remotos usam o recurso atualizado (sync/rebuild realizados na sessão via SSH/Syncthing; confirmação local no stinkpad pendente).
- [x] `make host -j$(nproc)` exit 0 sem warnings novos; smoke headless exit 124; `git diff --check` limpo.
- [x] Sem segredos/ROMs/BIOS/saves no repo; commits lógicos no branch correspondente sem push; não tocar `/home/lucas/Projetos/hiby-sonix-ytm`.

### Pendências VERIFICAR

- Device real R1/R3PII não conectado nesta sessão: repetir navegação visual GB/GBC/GBA, configurações, orientação/shaders e menu in-game em Português BR, English e um terceiro idioma; se a UI ainda mostrar chave crua, atualizar/reflashar o pacote de runtime (`/usr/resource/sonix/language`) ou o binário do device.
- Origem exata do relato (`gearboy_gba`, `gb_empty_note`, etc.): provável binário/runtime antigo, pois `gb_empty_note` não existe no histórico git; confirmar build/device do usuário.
- `src/gui/settings/settings.c` `TIMEZONES`/`SCREEN_OFF` e arrays dinâmicos cobertos pelo extractor; novos caminhos dinâmicos futuros devem ser adicionados ao extractor.
- Limites conhecidos de baixa severidade do checker: `rete = rete` (Italiano, palavra legítima, chave não usada) não é acusado; validação de placeholder `{}` é paridade manual; checagem do mirror é silenciosa se o diretório não existir.
- Confirmar localmente no stinkpad que a sincronização Syncthing e o rebuild refletem os 28 INIs tracked + 14 do mirror host.

## Revisão 12 — Relógio `--:--`, lockscreen inesperada, backdrop desalinhado

- **Objetivo:** corrigir relógio `--:--`, rastrear lockscreen não habilitada e realinhar/espelhar backdrop borrado conforme intenção do usuário.
- **Status:** itens 1-2 e 3 concluídos no host; validação em device R1/R3PII e resposta do usuário sobre a lockscreen pendentes
- **Arquivos-alvo:** topbar/relógio, `clock.c/.h`, `screensavergrid.c/.h`, `settings.c`, INIs, `cover.c` (`make_backdrop`, `cover_blur_fill`, `backdrop_dim`), pipeline de renderização do backdrop, layouts, Settings ▸ Screen/Display.
- **Commits de referência:** principal `metro-theme-cover-control-centre` = `3430c184924c678d72f830c36b54b2348429c076`; worktree GBA `gba-gpsp-skeleton` = `7a6b65d427ed7b7c87b58ed32ef33a0e29748a71`
- **Item 1 (relógio `--:--`) — host concluído; device pendente:** causa raiz: `clock_init()` aceitava a hora plausível de system/RTC/`last_seen` (`best >= 2025-01-01`) e a usava para `settimeofday`/`mark_reference`, mas `clock_set_flag` só ficava verdadeiro com `[clock] configured` (gravado por `clock_set()` ou NTP). No host sem config o system clock é plausível mas `clock_is_set()==0` → `clocklabel_refresh()` mostrava `--:--` e `timeset_needed()` pedia hora de novo. GDB host antes: `system=1797558072 rtc=0 remembered=0`, `clock_is_set=0`, label `--:--`. Correção em `src/system/device/clock.c` (`clock_init`): com `best` plausível, marca `clock_set_flag=true`, grava `configured=1` e, se não havia `last_seen` plausível, grava `last_seen=best` numa única `config_save()`; `best < CLOCK_PLAUSIBLE_FROM` continua deixando `--:--` (indisponibilidade real). GDB host depois: `clock_is_set=1`, label `22:44`, ticks do timer a cada 10 s (`wall=...267`/`...277`), INI recebeu `configured=1`/`last_seen`. `timeset_needed()` passa a falso quando há hora plausível. Timezone continua independente (host sem zona usa UTC; definida em Settings ▸ Date and time). Revisão posterior (`d515b5b`): quando `settimeofday(best)` falha, `best` cai para `system_now`; se esse fallback também for `< CLOCK_PLAUSIBLE_FROM`, `clock_init()` agora retorna antes de marcar/gravar (`clock_set_flag=false`, sem `configured`/`last_seen`). Reprodução host com `LD_PRELOAD` `time()=100`, INI `last_seen=2000000000`: log `could not set the system clock from the last time seen`, GDB `clock_set_flag=0`, `clock_is_set=0`, label `--:--`, INI sem `configured`. Risco residual conhecido: RTC plausível mas velho (bateria fraca/drift) ou `last_seen` antigo recebido como hora válida sem aviso — VERIFICAR no device. Commits `608712e`, `d515b5b`.
- **Item 2 (lockscreen inesperada) — host concluído; device pendente:** não existe feature/string `lockscreen` em `src`; as únicas telas de proteção são: (a) screensaver de wake (`[screen] screensaver`, default **off**, Settings ▸ Screen, deslizar para cima), (b) grade de capas (`[screen] screensaver_covers`, default **on** herdado da R8, aparece com carregador conectado + tela ligada + 10 s de inatividade e some com toque), (c) key lock físico (`[power] lock_keys_screen_off`, default off, não mostra tela). A origem compatível com "apareceu sem eu habilitar e não encontro o ajuste" é a grade de capas: default ligado em `screensavergrid_get_enabled()` e rótulo "Grade de capas"/"Cover grid" sem descrição. Correção: default passa a **off** (R12 prevalece sobre o default on da R8; quem já tem a opção ligada segue com ela) e Settings ▸ Screen ganhou notas explicativas para screensaver e grade de capas (`screensaver_note`, `screensaver_covers_note`, 14 idiomas × R1/R3PII + mirror host). GDB host após: `cover_grid_default=0`, `screensaver_default=0`, `clock_is_set=1`. `check-languages.py` OK (`1319 keys`, `runtime UI keys: 916`, mirror OK). Commit `bbd9fd8`. **Atualização R13 (pedido @197):** default volta a ser **só carregando** via `[screen] screensaver_covers_mode=1` (0 nunca, 1 carregando, 2 sempre após 10 s; bool legado compatível true→1/false→0); em modo sempre o screen-off/standby normal continua e a grade esconde/pausa ao dormir/overlay; ver evidência e commits em R8 (`f7d74f5`, `fadb08a`). Device R1/R3PII pendente.
- **Item 3 (backdrop) — host concluído; device pendente:** `make_backdrop` agora reflete a banda inferior do recorte quadrado exibido da capa em torno da emenda (mesmo X, Y invertido, escala 1:1, centro alinhado, cobertura total, sem esticamento) no painel de controles (Standard/Alternative/Waveform); no full-screen upright (Studio/letras) faz centre-crop preservando aspecto; a faixa inferior do screensaver permanece sem flip. `cover_blur_fill` voltou a centre-cropar por aspecto. Harness `tools/test_backdrop_alignment.c` + alvo `make test-backdrop-alignment`: capa sintética 480x480 assimétrica (blocos 4x2 e gradiente R=x/G=y), 480x800 (painel 480x320) e 480x720 (painel 480x240), blur 0/50/100, dim 0/42/100, caminhos fresh/cache/não-quadrado e `cover_blur_fill`; **483/483 checks OK** (antes da correção: 265/510 falhas, incluindo desalinhamento de borda/esticamento). Largura de transição blur 0/50/100 = 2/42/80 px (480x800) e 2/42/78 px (480x720); R10 `make test-backdrop-ink` continua OK. `make host -j$(nproc)` exit 0 sem warnings, smoke headless exit 124, `git diff --check` limpo.
- **Pergunta exata ao usuário (lockscreen):** a tela inesperada era a **grade de capas** (fundo preto com capas de álbuns que mexe/desliza, aparece com o carregador conectado após ~10 s com a tela ligada e some com um toque) ou a **proteção de tela de wake** (capa grande + título + relógio grande ao acordar, some deslizando para cima)? Se foi a grade, confirma que o default deve ficar **desligado** (mudado agora; a R8 pedia ligado) ou prefere manter ligado? Se foi outra tela (ex.: firmware original), descrever o que apareceu.
- **Pergunta exata ao usuário (semântica do espelho):** o backdrop do painel deve ser a reflexão vertical da capa abaixo da emenda (inverte Y, mantém X; implementado) ou um espelho esquerda-direita (inverte X, mantém Y)?

### Critérios de aceite (após confirmação)

- [ ] Relógio mostra hora corrente e atualiza corretamente em host e device; `--:--` somente em indisponibilidade real documentada. (Host validado; device pendente)
- [ ] Lockscreen: origem identificada; não aparece inesperadamente sem ativação, existe controle claro (ou comportamento padrão corrigido) e não quebra wake/standby/telas de proteção existentes. (Origem/default/textos validados no host; device e confirmação do usuário pendentes)
- [ ] Backdrop borrado alinhado/espelhado conforme intenção confirmada, verificado com capa de marcadores e blur 0/50/100 nos dois tamanhos e layouts; blur configurável preservado; sem regressão visual/memória.
- [ ] `make host -j$(nproc)` exit 0 sem warnings novos; smoke headless exit 124; `git diff --check`; i18n `check-languages.py` se tocar INIs; commits no branch atual sem push; não tocar `/home/lucas/Projetos/hiby-sonix-ytm`; preservar untracked e nunca commitar ROM/BIOS/saves.

### Pendências VERIFICAR

- Device R1/R3PII: confirmar relógio com RTC real após boot, wake/standby e após NTP; sem RTC/`last_seen`/system plausível deve continuar mostrando `--:--` e abrindo o painel de data/hora.
- Device R1/R3PII: verificar risco de RTC plausível mas velho (bateria fraca/drift) ou `last_seen` antigo ser aceito silenciosamente como hora válida (sem aviso/painel de data e hora).
- Device R1/R3PII: validar grade de capas no default (só carregando, 10 s existente + timeout normal de tela/standby) e modos Sempre/Nunca em Settings ▸ Screen; validar toque/tecla/desconexão, hide ao dormir/standby/lock/overlays e textos dos 14 idiomas.
- Resolvido no host por pedido @197: default da grade = só carregando (`screensaver_covers_mode=1`; compatível com bool legado), modos Sempre (após 10 s) e Nunca; conflito com `PLAN.md` R8 (default on) compatível com charger-only. Device pendente.
- Resolvido no host: pedido @197 define default só carregando + modos configuráveis; confirmar no device R1/R3PII.
- Semântica visual desejada do "espelho" do backdrop: confirmar com o usuário se é reflexão vertical abaixo da capa (inverte Y, mantém X; implementado/verificado no host) ou espelho esquerda-direita (inverte X, mantém Y).
- Backdrop item 3: validar visualmente no device R1/R3PII (480x800/480x720, tema claro/escuro, Standard/Alternative/Waveform/Studio/lyrics) e confirmar que a reflexão/recorte atende; sem alocação full-screen extra por frame (memória inalterada).

## Extra — Commit do git no About e valores simulados no host (pedido atual)

- **Objetivo:** Settings ▸ About mostrar o número do commit; host mostrar info simulada do R1 mesmo sem `system-info.json`; device manter valores reais.
- **Status:** concluído
- **Arquivos:** `sonix-player/Makefile`, `src/system/device/sysinfo.c/.h`, `src/gui/settings/systempage.c`, nova chave `system_git_commit` nas 28 INIs R1/R3PII + 14 do mirror host.
- **Implementação:** Makefile injeta `-DGIT_COMMIT=\"$(git rev-parse --short HEAD)\"`; sem git/tarball não define e `sysinfo.c` usa `unknown`. Nova linha "Commit" no About via `tr("system_git_commit")`. Fallback `#ifdef HOST_BUILD` em `sysinfo_load()` preenche device/dac/OS/build com o mesmo R1 do arquivo e serial `R1SIM00000000` quando o JSON falta; no device o caminho real (arquivo de firmware + efuse) é inalterado.
- **Diagnóstico dos "—":** não é regressão de código (`sysinfo.c` intacto desde `04680a1`). No host os valores vêm de `usr/resource/sonix/components/system-info.json`, arquivo **untracked** presente só na árvore de código: fora dela o app nem inicia (faltam fontes), e com resources parciais tudo vira "—". Serial sempre veio do efuse (`/proc/jz/efuse/efuse_chip_id`), inexistente no host — por isso "Serial" era "—" mesmo com o JSON presente.
- **Evidência:** GDB host `sysinfo_git_commit()='a4a667e'`, About com JSON: device HiBy R1, DAC Cirrus Logic CS43131, OS 1.3.3, build 261120261333, serial R1SIM00000000; sem JSON (CWD temporário com fontes): mesmos valores, build `unknown`, commit presente. `python3 tools/check-languages.py` OK (1291 chaves), `make host` exit 0 sem warnings novos, smoke headless exit 124, `git diff --check` limpo.
- **Pendência:** serial do device permanece real; rebuild final após o commit para o binário carregar o hash novo.

## Revisão 13 — Overlay de contraste no backdrop do Now Playing (planejamento)

- **Objetivo:** uniformizar contraste em fundos claros/escuros sem mudar o tema global. Com brilho efetivo do fundo embaçado **acima de 66%**, overlay **branco 8%** de opacidade; **abaixo**, overlay **preto 8%**.
- **Status:** planejado; sem código nesta revisão.
- **Arquivos-alvo (futuro):** `cover.c/.h`, `player.c/.h` (`apply_backdrop_dim`, `player_refresh_backdrop`, `apply_cover_result`), layouts do Now Playing, harness de contraste.
- **Implementação prevista:** aplicar **após blur + dim e antes do foreground**; limiar 66% (acima branco; abaixo/igual preto); opacidades 8%. Sem varredura de imagem por frame na GUI: calcular junto do backdrop/luminância cacheada, sem alocação por frame. **Interação R10:** o overlay muda a luminância efetiva usada pela R10; reavaliar a escolha de ink preto/branco após o overlay (não sobre o valor pré-overlay).

### Critérios de aceite

- [ ] Overlay branco 8% acima de 66% e preto 8% abaixo, aplicado após blur+dim e antes do foreground, somente no backdrop do Now Playing; tema global inalterado.
- [ ] Escolha de ink da R10 reavaliada após o overlay; sem varredura de imagem por frame na GUI.
- [ ] Métricas antes/depois (capas claras/escuras/médias, brilho 0/42/100, 480x800/480x720): texto ≥4.5:1, ícones ≥3:1, acento validado (preservado ou exceção documentada).
- [ ] Sem regressão de blur/backdrop/acento/Metro, R7/R8/R9/R10/R12; `make host` exit 0 sem warnings novos; smoke headless exit 124; `git diff --check`; commits no branch atual sem push.

### Pendências VERIFICAR

- 66% em luminância relativa WCAG vs percepção visual (ajuste do limiar após teste visual).
- Interação do overlay com o acento (slider/knob/play) e eventual validação/ajuste.
- Aplicação em lyrics, Studio e Metro (backdrop próprio/ausente).
- Device R1/R3PII: contraste e visual do overlay nos dois painéis e layouts.
