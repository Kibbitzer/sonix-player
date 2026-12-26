# PLAN — Sonix Player fork (Tartarus6 v1.3.4 + 139 commits)

Escopo: somente `/home/lucas/Projetos/sonix-player`. **Não tocar** `/home/lucas/Projetos/hiby-sonix-ytm`. Sem deps novas. Sem push. Host de desenvolvimento: Fedora/Linux; `make host`, `make target`, `make check-abi`.

Estado atual: **2026-12-26**. Revs 1–52 e correções pós-Rev52 concluídas. `r1.upt` reempacotado com `cacd8b7`; HiBy não estava montado, sync pendente.

## Estado atual (2026-12-26)

- Últimos commits:
  - `cacd8b7` test: `test_theme_schedule` fixa tema Dark antes das checagens de AMOLED (evita dependência do horário no agendamento).
  - `c2d069b` home: ease do inset do mini-player + re-fit dos tiles (`gridpage_home_inset_apply`, `home_miniplayer_ease_step`, `test_home_ease.c`).
  - `304de60` capas: warm-up de vizinhos, impostor low-res, previews e prefetch (`cover_thumb_preview`, `coverloader_request_preview`/`take_preview`, prefetch de próxima/anterior, Sleeves worker `seen_here` atômico, CoverFlow prefetch por centro arredondado).
  - `7aac690` preboot: toque MT sem `ABS_X/Y`, coordenadas por pixels, down antes de posição, múltiplos key devices (`md-gpio-keys`, `jz adc keyboard`, fallback `event0/2`).
  - `2411fda` Rev52: RageOS UI (6 toggles), seletor pré-boot Sonix OS/Rockbox, Sleeves CoverFlow, correções de tema/i18n.
  - `30be934` Rev48–49: visualizer, SimpleDark, iPod view, YTM/UI.
- Builds/artefatos ignorados (`.gitignore`): `sonix-player/build_*`, `sonix_player*`, `sonix_launch`, `lvgl/`, tarballs/deps, `tmp/`, `streaming-keys.*`, `sonix-packer/*.upt` e binários.
- Testes novos/atualizados: `make test-preboot`, `test-rageos`, `test-home-text`, `test-medialist-window`, `test-flow-sleeves`, `test-cover-warmup`, `test-home-ease`, `test-theme-schedule`, `test-quickpanel-art` — todos passando; `make host`, `make target`, `make check-abi` OK.

## Histórico resumido

| Rev | Entrega |
|---|---|
| 1–2 | Tema Metro, capa no control centre, ícones Metro |
| 3–5 | Cover Flow configurável/horizontal/3D, gestos do player, backdrop |
| 6 | GBA (emulador/port) |
| 7–11 | Sleep/atalhos, screensaver grade capas, mini-player, contraste, i18n GBA |
| 12–16 | Relógio/lockscreen/backdrop, overlay contraste, double-tap lyrics, card quickpanel, AA capas |
| 17–18 | Plano YTM on-device e porte ap80 (busca/stream/cache/sync letras/favoritos) |
| 19–22 | Build target MIPS/glibc 2.22, Glass/ícones/fontes, album grid, playlists `SDM3U_` |
| 23–27 | Menu text mode, visualizer (todos modos), SimpleDark, iPod view, lyrics bg, grid só capas, review |
| 28–47 | Correções quickpanel/mini-player/YTM, fontes Roboto/IBM Plex, peso/tamanho, brilho e tema agendados, download YTM com tags, Home text-only Zune, offline YTM, vários ajustes de UI/contraste/backdrop |
| 48–49 | Visualizer, SimpleDark, iPod view; correção freeze ao trocar SimpleDark |
| 50–51 | SimpleDark: grade 2x3 e ícones coloridos corrigidos; inset de legenda |
| 52 | RageOS seletivo, preboot selector, Sleeves CoverFlow, AMOLED/theme fixes, i18n |
| pós-52 | Preboot touch/keys (`7aac690`), capas warm-up/impostor/preview (`304de60`), Home mini-player ease (`c2d069b`), teste tema horário determinístico (`cacd8b7`) |

## Features relevantes

- **Temas:** dark/light, Metro, SimpleDark, AMOLED black; troca persistida `[ui] theme=3` (SimpleDark), agendamento claro/escuro e brilho por horário.
- **Rev52 RageOS (6 toggles independentes, default off):** Visualizer, Home screen, Quick Settings, iPod mode, Now Playing layout, mini-player. Persistidos em `/usr/data/device_config.ini` seção `[rageos]` (`rageos.{c,h}`); ação “Restaurar padrões Sonix OS”. Todos off = Sonix OS original.
- **Seletor pré-boot:** só aparece se `/mnt/sd_0/.rockbox` existir. Volume+/− navega (wrap), Power/Enter confirma, toque simples nas linhas, timeout 5 s escolhe última escolha (`[preboot] last_choice=sonix|rockbox`, default Sonix OS). Antes do Rockbox: fecha fb/input/FreeType, copia `rockbox.r1`/`rockbox.r3proii` para `/tmp`, `bt_suspend`, exec com `LD_LIBRARY_PATH=/mnt/sd_0/.rockbox`; falha cai no Sonix OS. Toque aceita `ABS_MT_POSITION_*` sem `ABS_X/Y`, range `0..size-1` quando não declarado/inválido, e down antes da posição é tratado.
- **Sleeves CoverFlow:** `src/gui/nowplaying/flow.{c,h}` + `sleeves.{c,h}`, formato 164 px empacotado, cache LRU/versionado, modos linha/coluna, prefetch por ranking.
- **Capas:** `cover.{c,h}` (thumb cache em disco, preview/impostor de escala menor), `coverloader.{c,h}` com slots, prioridade, warm-up de vizinhos, prefetch de próxima e anterior (`player.c` sem checar progresso), `medialist.c` mostra preview e troca para nítida. `coverflow.c` dispara prefetch quando muda o centro arredondado; `sleeves.c` avança passe ao mudar `sl_here` (atômico).
- **Home/mini-player:** inset animado por smoothstep 180 ms (16 ms tick), `miniplayer_inset_h()` devolve `home_inset`, `gridpage_home_inset_apply()` refaz geometria dos tiles sem rebuild; snap sem animação se motion off ou tela apagada.
- **i18n:** 14 idiomas × 3 árvores (`sonix-player/usr/resource/sonix`, `sonix-packer/assets/R1/...`, `sonix-packer/assets/R3PII/...`), `tools/check-languages.py` (1418 chaves; host espelha R1; 920 chaves runtime de UI).
- **YTM:** streaming/cache/offline, sync favoritos/playlists, download com tags em `trackmenu`, álbuns favoritos, letras via LRCLIB por videoId.

## Arquivos-fonte chave (relativos a `sonix-player/`)

- Shell/UI: `src/gui/shell/{theme,gridpage,main_menu,quickpanel,topbar,gui}.c/.h`, `src/gui/shell/icons.{c,h}` (gerado por `tools/svg_to_lvgl.py`).
- Settings/RageOS: `src/gui/settings/{rageos,appearance,musicsettings,screensaver,screensavergrid}.c`.
- Now Playing: `src/gui/nowplaying/{player,cover,coverloader,coverflow,flow,sleeves,miniplayer,visualiser,trackmenu}.c`.
- Library: `src/gui/library/medialist.c`.
- Sistema: `src/system/device/{preboot,system}.{c,h}`, `src/main.c`, `src/system/core/config.{c,h}`, `src/system/device/system.h`.
- Testes host: `tools/test_{preboot,rageos,home_text,quickpanel_art,cover_warmup,home_ease,flow_sleeves,medialist_window,backdrop_ink,backdrop_alignment,theme_schedule,brightness_schedule,visualiser_audio,ytm_*,ytmdl*}.c`.

## Build / testes / pack

```sh
cd /home/lucas/Projetos/sonix-player/sonix-player
make host -j$(nproc)                      # binário host (SDL)
make target -j$(nproc)                    # MIPS toolchain; gera sonix_player + sonix_launch
make check-abi                            # glibc <= 2.22
make test-preboot test-rageos test-home-text test-quickpanel-art \
     test-cover-warmup test-home-ease test-flow-sleeves test-medialist-window \
     test-backdrop-ink test-backdrop-alignment test-theme-schedule \
     test-brightness-schedule test-visualiser-audio test-ytm-albums \
     test-ytmdl test-ytmdl-menu
python3 tools/check-languages.py
git -C /home/lucas/Projetos/sonix-player diff --check
# smoke host headless:
SDL_VIDEODRIVER=dummy SONIX_NO_MOUNT=1 SONIX_NO_SYSSERVER=1 \
  SONIX_SD_ROOT=/tmp/opencode/sonix-sd timeout 6 ./sonix_player_host
# pack (a partir de sonix-player/):
cp sonix_player ../sonix-packer/sonix_player
cp sonix_launch ../sonix-packer/sonix_launch   # opcional/stock
cd ../sonix-packer && ./sonix_firmware_packer.sh --strip-debug-tools
# limites: rootfs.squashfs <= 47,185,920 B; nunca empacotar r1 no r3proii
```

Smoke esperado: saída `124` (timeout), sem crash. Testes de harness imprimem `N checks, 0 failed` (alguns `all N checks passed`).

## Artefatos do último pack (`cacd8b7`)

- `sonix-packer/r1.upt`: 47,970,304 B, sha256 `2a2380172e22582f74ba151125651d74fd206bde23f4068a335c71d2d3f483af`.
- `sonix-packer/sonix_player`: 15,775,476 B, sha256 `9bbaaa5161607c7354da19ceaed3eab7b86e05b30017c72765a97f61f7ea9bfc`.
- `sonix-packer/sonix_launch`: 1,952 B, sha256 `7da1c42624d3d3dcc7229af000d7f0a37fe939de1f0cc5918b7e5bb0bc814785`.
- `rootfs.squashfs`: 44,609,536 B (limite 47,185,920 B); `build_version dev-cacd8b7-261220261502`.
- Packer emite aviso de `sonix_player.sh` com linha indentada (`/usr/bin/sonix_player`) e não instala `sonix_launch`; fluxo stock continua executando o player e rebootando após saída.
- Contém `7aac690`, `304de60`, `c2d069b`, `cacd8b7` (pack anterior era `2411fda`).

## Sincronização HiBy / dispositivo

- Última checagem (2026-12-26): `/run/media/lucas/HiBy` não estava montado; nenhum mount/unmount feito, cópia não realizada.
- Copiar apenas com o cartão montado em `/run/media/lucas/HiBy` (`/dev/sda`). **Não montar** se ausente; apenas deixar artefatos prontos.
- Copiar `sonix-packer/r1.upt` e `sonix-packer/sonix_player` para `/run/media/lucas/HiBy/`, `sync`, conferir sha256 nos dois lados.
- Teste no device:
  - `r1.upt` exige flash completo do firmware.
  - Alternativa dev: copiar `sonix_player` para `/mnt/sd_0/sonix_player` e usar flag `/usr/data/copy-from-sd0` (não cobre o seletor pré-boot; ele está no binário empacotado).
  - R3 Pro II usa `r3proii.upt` (assets `R3PII/`), nunca `r1.upt`.

## Próximos passos

1. Copiar `r1.upt` e `sonix_player` ao HiBy quando montado e conferir sha256 nos dois lados.
2. Testar no R1: toque e teclas no seletor pré-boot (Sonix OS/Rockbox, timeout, handoff), troca de faixa com caps warm-up, Home ease do mini-player.
3. Validar visual no R1 e R3 Pro II (480x800 e 320x640/480x720).

## Limitações conhecidas / pendências

- Preboot: UI em inglês, depende de FreeType/fontes do resource (sem fonte não desenha texto); timeout sem contagem; reconhece `.rockbox` só em cartão já montável; fallback de key devices `event0`/`event2`.
- Packer `sonix_player.sh` com linha indentada: `sonix_launch` não é instalado pelo script oficial.
- Confirmar em device apenas; sem teste real de hardware nesta sessão.
- `/home/lucas/Projetos/hiby-sonix-ytm` intocado por regra.
