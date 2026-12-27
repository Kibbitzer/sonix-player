# PLAN — Sonix Player fork (Tartarus6 v1.3.4 + 139 commits)

Escopo: somente `/home/lucas/Projetos/sonix-player`. **Não tocar** `/home/lucas/Projetos/hiby-sonix-ytm`. Sem deps novas. Push autorizado pelo usuário nesta rodada somente para o fork `origin` (`Kibbitzer/sonix-player`, branch `main`); não tocar em `upstream`. Host Linux: `make host`, `make target`, `make check-abi`.

Estado: **2026-12-26**. Base empacotada `cacd8b7` (Rev52 + preboot/sleeves/capas/home ease). **P0 (#2/#3 capas) implementado** em working tree; build host/target/check-abi OK, smoke 124, testes P0/regressão OK; revisão independente final bloqueada por infra de modelo; validação em device pendente. **P0.3 aprovado pelo usuário (2026-12-26):** prefetch em decode único + entrega (build, commit, device, push fork). P1–P3 não executados.

## Ordem de prioridade

1. **P0 — Capas:** #2 lista com scroll rápido; #3 troca de faixa no player (gesto e botão).
2. **P1 — Preboot:** #1 mapa de teclas/toque; #8 menu inoperante em boot normal.
3. **P2 — Now Playing:** #4 ocultar capa no Alternate em lyrics; #5 cantos arredondados no Alternate; #6 botão Fila no layout padrão.
4. **P3 — Home:** #7 Metro de volta como padrão; RageOS Home como opção separada.

---

## P0.1 — #2 Scroll rápido da lista de músicas com capas lentas

**Problema:** `medialist.c` só pede preview para linhas visíveis no `thumbs_update`, com poll de 150 ms, slot único no worker e fila que ainda disputa com warm/prefetch. Scroll rápido troca as linhas antes do decode terminar; o resultado é capa atrasada, enquanto screensaver/CoverFlow já usam capas 164 px empacotadas/cacheadas.

**Arquivos:** `sonix-player/src/gui/library/medialist.c`, `sonix-player/src/gui/nowplaying/coverloader.{c,h}`, `sonix-player/src/gui/nowplaying/cover.{c,h}` (e caminho de cache empacotado de `sleeves.c`/`screensavergrid.c` se o lookup puder ser compartilhado).

**Mudanças:**
- Criar pedido em lote de janela da lista no `coverloader` (`coverloader_request_list_window` ou equivalente): ordem = linhas visíveis de cima para baixo, depois vizinhança acima/abaixo; fonte deduplicada; geração/epoch cancela pedidos antigos quando o scroll salta.
- Prioridade do worker: pedidos visíveis da lista à frente de warm/prefetch/saver; coalescer o mesmo source; não enfileirar de novo preview já pronto.
- No `medialist.c`, aplicar preview/capa em cache imediatamente no bind e a cada `thumbs_update`; reduzir poll para ~33 ms só enquanto houver linhas visíveis pendentes e voltar a 150 ms em idle. Invalidar/atualizar só a linha alterada.
- Durante scroll rápido, mostrar arte de cache sem esperar decode; adiar rebind fino/estado final ~60–80 ms após o scroll parar. Ao parar, pedir visíveis primeiro e pré-aquecer uma tela acima/abaixo.
- Compartilhar cache de miniaturas: `cover_thumb_preview` já candidata 64/72/134/164/210/256; garantir que o caminho de pack/cache do screensaver/Sleeves alimenta o mesmo `thumb_db` por source e que `cover_thumb_warm` gera 72 + 164/210 num único decode. Assim o que já aparece instantâneo no screensaver/Sleeves reutiliza na lista.
- Não bloquear UI thread com decode; nenhum arquivo novo de dependência.

**Aceite:** capa cacheada aparece no primeiro frame do scroll; primeira passada sem cache mostra preview assim que o worker resolve a linha visível, sem ficar atrás de warm/prefetch; voltar a uma linha já vista é instantâneo.

**Testes:** estender `tools/test_cover_warmup.c` para cache compartilhado 72/164/210/256 e preview imediato; adicionar/estender harness de `coverloader` para prioridade, deduplicação e cancelamento por epoch se viável; `test_medialist-window` e `test-flow-sleeves` seguem passando.

---

## P0.2 — #3 Troca de faixa no player: capa e animação lentas/stutter

**Problema:** no commit do gesto, se a capa vizinha não está pronta, o slide-out fica esperando decode da capa nova e do backdrop; o backdrop full-screen e o decode pesado competem no worker único. Troca por botão não usa vizinho pré-carregado. Prefetch próximo/anterior é baixa prioridade e não garante preview no tamanho do player.

**Arquivos:** `sonix-player/src/gui/nowplaying/player.c`, `sonix-player/src/gui/nowplaying/coverloader.{c,h}`, `sonix-player/src/gui/nowplaying/cover.{c,h}`.

**Mudanças:**
- Prefetch de próximo/anterior em prioridade alta durante reprodução estável: gerar primeiro preview/thumb no tamanho do player (candidatos já existentes, priorizando 210/164/256/72) e depois capa cheia/backdrop em job separado. Manter só os 2 vizinhos e descartar jobs obsoletos ao trocar de faixa.
- Separar “preview do player” de “capa cheia + backdrop”: `coverloader` atende preview do player/vizinho antes de lista/warm; backdrop nunca segura o slide da capa.
- Gestão de geração no commit: ao trocar faixa (gesto ou botão), iniciar a animação imediatamente com preview em cache ou placeholder; promover a capa cheia no lugar quando chegar; ignorar resultado atrasado de faixa antiga.
- No gesto, solicitar vizinho ao começar o arrasto em prioridade elevada; no commit, nunca esperar decode para terminar slide-out/slide-in. No botão, usar o mesmo caminho de preview imediato. Pausar warm/fundo/list durante a transição.
- Revisar `cover_fx_commit`/constantes de animação: começo no commit, sem callback bloqueante; manter 60 fps com pouco trabalho por frame; não redesenhar backdrop full-screen a cada frame; duração curta e sem stutter (ajustar constantes só se necessário).
- Reutilizar previews gerados pelo prefetch também na lista/Sleeves (mesmo cache).

**Aceite:** gesto ou botão inicia slide no frame da troca usando preview/placeholder; nenhum hold à espera de decode; capa cheia/backdrop entram depois sem piscar capa antiga; próximo/anterior pré-aquecidos após idle; animação fluida sem stutter perceptível.

**Testes:** estender `test_cover_warmup.c` para prefetch/preview do player e tamanhos compartilhados; teste host de lógica de geração/cancelamento/promoção de vizinho (extrair helper puro se necessário); `test_flow_sleeves` e `test_backdrop_*` seguem passando.

---

## P0.3 — Follow-up aprovado (2026-12-26): prefetch em decode único

**Problema:** `coverloader_prefetch_player()` ainda dispara preview (`cover_thumb_warm` com 210/164/256/72/134/64) e depois full (`cover_prefetch_player`), decodificando a mesma fonte duas vezes no worker único; o full prefetch gera só capa (`0,0`, sem backdrop) e fica atrás do player, vizinho e linhas visíveis da lista. Resultado: delay residual ao trocar de faixa se o preview ainda não terminou.

**Arquivos:** `sonix-player/src/gui/nowplaying/cover.{c,h}`, `sonix-player/src/gui/nowplaying/coverloader.{c,h}`, `sonix-player/src/gui/nowplaying/player.c`, testes `tools/test_cover_warmup.c`, `tools/test_coverloader.c` (e `Makefile` se novo harness).

**Mudanças:**
- Prefetch de próximo/anterior em **um único decode** no tamanho do player: gerar a capa full no tamanho pedido e derivar/armazenar dela os thumbs/preview 210/164/256/72/134/64 no cache compartilhado; não chamar `cover_thumb_warm` + `cover_prefetch_player` como dois decodes.
- Unificar fase preview/full do prefetch: publicar preview/capa e cache assim que o decode único terminar; manter pedido de player/vizinho acima de lista/warm; descartar por epoch/geração trabalho obsoleto.
- Backdrop continua separado do slide da capa (carregar depois/em job próprio se necessário); prefetch não deve segurar animação.
- Manter prefetch de next/prev em `player.c` com prioridade adequada e sem duplicar decodes; não alterar escopo de lista/player além disso.
- Teste de harness demonstrando que um prefetch gera capa + thumbs com uma decodificação/armazenamento compartilhado (ou contagem de build/decode equivalente) e que prioridade/dedup continuam corretos.

**Aceite:** após idle na faixa atual, próxima e anterior têm capa no tamanho do player e thumbs em cache com um decode por fonte; troca por gesto/botão não espera segundo decode.

**Entrega solicitada pelo usuário:**
1. Implementar, buildar (`make host`, `make target`, `make check-abi`), rodar testes/smoke/check-languages/diff --check conforme este plano.
2. Commitar as mudanças pendentes deste P0 + P0.3 sem `git add -A` indiscriminado; commits claros.
3. Empacotar e, se `/run/media/lucas/HiBy` estiver montado, copiar `r1.upt` e `sonix_player`, `sync`, conferir sha256; não montar se ausente; nunca empacotar r1 no R3 Pro II.
4. Push para o fork `origin` (`Kibbitzer/sonix-player`, branch `main`), nunca `upstream`; reportar hashes/status.

---

## P1.1 — #1 e #8 Preboot: teclas físicas, toque e boot normal

**Problema:** `preboot.c` só aceita `KEY_VOLUMEUP/DOWN` + setas para navegar e `KEY_POWER/ENTER` para confirmar; ignora `KEY_PLAYPAUSE`. A descoberta de teclado aceita só nomes exatos (`md-gpio-keys`, `jz adc keyboard`) e cai em `event0/event2` fixos; ordem/timing de `/dev/input` muda entre boot frio/pós-update e boot normal. Toque também depende de descoberta única no arranque. Resultado: botões mortos no boot normal.

**Relato novo (adicionar ao #8/ISSUES):** navegação da seleção do preboot funciona, mas escolher Rockbox não inicia o Rockbox; o aparelho sempre volta ao firmware Sonix. `preboot_run_if_wanted` retorna da seleção, chama `launch_rockbox` e, se `execve` falhar ou arquivo não existir, cai silenciosamente no Sonix (`preboot: starting Sonix OS`).**

**Arquivos:** `sonix-player/src/system/device/preboot.c`, `sonix-player/src/system/device/preboot.h`, `sonix-player/tools/test_preboot.c`.

**Mudanças:**
- Mapa de ações:
  - `KEY_VOLUMEUP`/`KEY_UP` → `UP`; `KEY_VOLUMEDOWN`/`KEY_DOWN` → `DOWN`.
  - `KEY_PLAYPAUSE`, `KEY_POWER` (e `KEY_ENTER` como compatibilidade) → `CONFIRM`.
  - Volume nunca confirma; Play/Pause ou Power confirma.
- Descoberta robusta de entrada: enumerar `event*` por capacidade (`EV_KEY` + bits de teclas relevantes), não só por nome exato; excluir nó de toque; manter allowlist como caso conhecido. Aumentar/gerenciar `MAX_KEY_FDS` se necessário.
- Retry/re-scan de `/dev/input` no arranque (janela curta, p.ex. até ~500 ms) e durante o loop enquanto faltar teclado/toque; não usar `event0/event2` fixos como única alternativa. Reabrir se dispositivo sumir/chegar depois.
- Toque: validar dispositivo por `EV_ABS`/`INPUT_PROP_DIRECT` mesmo com detecção tardia; drenar/ignorar eventos iniciais obsoletos; manter suporte MT e tap por linha.
- Atualizar dica visual: `Vol +/-: select   Play/Pause or Power: boot`.
- Investigar e corrigir o launch do Rockbox (`launch_rockbox`): registrar errno de `copy_file`/`execve` e caminho usado; verificar nomes reais dos binários por modelo (`rockbox.r1`/`rockbox.r3proii`), montagem `noexec` de `/tmp` e do SD, permissões, espaço, bibliotecas dinâmicas em `.rockbox` (com `LD_LIBRARY_PATH` apontando para SD `noexec` pode falhar), ambiente mínimo passado em `envp` (preservar `environ` em vez de só `LD_LIBRARY_PATH`), e necessidade de `chdir`/argumentos. Tentar execução direta do cartão se `/tmp` for `noexec`, e fallback com diagnóstico explícito — não cair mudo no Sonix.
- Manter fallback para Sonix só quando o Rockbox realmente não estiver disponível/executável, com log do motivo; não alterar timeout/last-choice sem necessidade.
- Diagnóstico opcional de baixo custo (log de tipo/código no cartão/console) apenas atrás de debug, sem depender dele para o fluxo normal.

**Aceite:** em boot normal e após atualização, Vol+/Vol− movem cima/baixo, Play/Pause e Power confirmam, toque seleciona linha; escolher Rockbox efetivamente executa o Rockbox (ou falha com motivo registrado), não volta sempre ao Sonix.

**Testes:** estender `test_preboot.c`: mapeamento Play/Pause→confirm, Volume+/−→navegação, Power→confirm, release/sync ignorados; classificação de device por capacidade além do nome; timeouts/navegação/wrap existentes. Validar em device R1.

---

## P2.1 — #4 Alternate + lyrics: ocultar capa mantendo background

**Arquivos:** `sonix-player/src/gui/nowplaying/player.c`.

**Mudanças:**
- Em `layout_alt_now`, quando a visão de lyrics estiver ativa (`lyrics_now`/progresso de lyrics), ocultar `cover_img` e elementos sobrepostos da capa (`alt_text_col`, `alt_fav_circle`, badges) em vez de apenas deslocar a capa; manter `studio_bg`/backdrop full-screen e texto de lyrics visíveis.
- Ao sair de lyrics, restaurar capa e overlays; garantir que abrir/fechar lyrics e trocar faixa não deixe estado preso.
- Testar que background continua visível e sem buraco/preto indevido.

**Testes:** host/compilação + teste de estado puro se extrair helper; validação visual no host/R1.

---

## P2.2 — #5 Alternate: capa com cantos levemente arredondados

**Arquivos:** `sonix-player/src/gui/nowplaying/player.c` (e tema/token de raio se necessário).

**Mudanças:**
- Aplicar raio pequeno e clipe arredondado somente à arte da capa no layout Alternate: usar wrapper/objeto de recorte dedicado ao redor de `cover_img`/`cover_next_img` (`radius` ~10–14 px em 480, proporcional em 320, `clip_corner=true`, overflow oculto), sem cortar pills/fav do `cover_panel`.
- Fora do Alternate, manter raio 0/retangular original. Garantir que animação de swipe e troca de capa respeitam o recorte.

**Testes:** compilar host/alvo, smoke visual; sem regressão em `test_backdrop_*`.

---

## P2.3 — #6 Now Playing padrão: botão Fila no topo direito

**Arquivos:** `sonix-player/src/gui/nowplaying/player.c`, `sonix-player/src/gui/nowplaying/trackmenu.{c,h}` (já expõe `trackmenu_open_queue()`), `sonix-player/src/gui/shell/icons.{c,h}` só se faltar ícone.

**Mudanças:**
- Criar botão `queue_btn` no canto superior direito do layout padrão, espelhando o botão voltar (mesmo estilo/ink/área de toque). Clique chama `trackmenu_open_queue()` para música; ocultar quando não se aplica ou em layouts que não são o padrão.
- Sincronizar visibilidade/posição com o botão de lyrics quando o painel de lyrics estiver ativo: ficar ao lado, sem sobreposição (ex.: Fila no topo direito e lyrics ao lado; ou Fila deslocado à esquerda do lyrics). Reaproveitar `back_btn_centre_y()` e margens existentes.
- Atualizar estado em troca de layout, abertura/fechamento de lyrics, sheets/overlays e retorno da fila. Reutilizar a chave i18n existente `trackmenu_queue` se houver texto; se criar texto novo, atualizar as 3 árvores de idioma.
- Remover/ajustar o acesso antigo pela reticências só se conflitar; manter comportamento de livros intacto.

**Testes:** extrair helper de posicionamento/visibilidade testável se possível e adicionar teste host; compilar `make host`/`make target`; validação visual 480x800 e 320x640.

---

## P3 — #7 Home Metro restaurada; RageOS Home como opção separada

**Problema:** o toggle único `[rageos] home_screen` mistura ordem/customização/aparência RageOS com a home; quando ativo substitui a home Metro. A home Metro precisa voltar a ser o padrão e o RageOS Home precisa de opção própria, sem ser arrastado pelos outros toggles RageOS.

**Arquivos:** `sonix-player/src/gui/settings/rageos.{c,h}`, `sonix-player/src/gui/settings/appearance.c` (ou tela de settings adequada), `sonix-player/src/gui/shell/main_menu.{c,h}`, `sonix-player/src/gui/shell/gridpage.{c,h}`, `sonix-player/src/gui/shell/rageos_ui.h`, `sonix-player/src/gui/nowplaying/miniplayer.c` se afetar inset, testes `test_rageos.c`/`test_home_text.c` e novo teste de estilo de home.

**Mudanças:**
- Introduzir opção explícita de estilo da home, independente dos 5 toggles RageOS: ex. `[ui] home_style = metro|rageos` (ou inteiro 0/1), **default Metro**. Persistência e restore de RageOS não alteram a home.
- Remover `HOME_SCREEN` da lista de toggles RageOS (ou mantê-lo apenas como alias legado não exibido) e não deixar `[rageos] home_screen` antigo sobrescrever o novo default; garantir que instalação existente volte para Metro até escolher RageOS de propósito.
- `fill_entries`: ordem Metro fixa (`music, streaming, wireless, audiobooks, more, settings`) e ícones Metro conforme `icon_theme`; ordem RageOS (`settings` antes de `more`) e reordenação `[home] tiles` só quando `home_style=rageos`.
- `gridpage`/`main_menu`: estilo de cards RageOS (fundo preto, cards, acentos, inset próprio do mini-player, topbar) somente quando `home_style=rageos`; com Metro, usar tema/geometria/inset Metro originais e permitir os outros toggles RageOS ligados sem trocar a home.
- Adicionar seletor “Home: Metro / RageOS” em opção separada de settings (preferencialmente Aparência ou seção própria), com refresh imediato de `main_menu`, `gridpage` (incluindo `gridpage_home_inset_apply`/refresh de estilo) e mini-player. Textos novos de i18n nas 3 árvores se necessário.
- Atualizar `test_rageos.c` (contagem/chaves), `test_home_text.c` e adicionar teste de estilo/default/persistência/independência.

**Aceite:** boot limpo e configs antigas mostram home Metro; ligar outros toggles RageOS não muda home; escolher RageOS Home mostra a home RageOS separada; voltar para Metro restaura exatamente a home Metro.

---

## Build, testes e verificação

```sh
cd /home/lucas/Projetos/sonix-player/sonix-player
make host -j$(nproc)
make target -j$(nproc)
make check-abi

make test-preboot test-rageos test-home-text test-quickpanel-art \
     test-cover-warmup test-home-ease test-flow-sleeves test-medialist-window \
     test-backdrop-ink test-backdrop-alignment test-theme-schedule \
     test-brightness-schedule test-visualiser-audio test-ytm-albums \
     test-ytmdl test-ytmdl-menu
# incluir novos testes de player/home/capas adicionados ao Makefile

cd /home/lucas/Projetos/sonix-player
python3 tools/check-languages.py
git diff --check
```

Smoke host headless (esperado exit `124`, sem crash):

```sh
cd /home/lucas/Projetos/sonix-player/sonix-player
SDL_VIDEODRIVER=dummy SONIX_NO_MOUNT=1 SONIX_NO_SYSSERVER=1 \
  SONIX_SD_ROOT=/tmp/opencode/sonix-sd timeout 6 ./sonix_player_host
```

Pack (só depois de aprovado/validado; a partir de `sonix-player/`):

```sh
cp sonix_player ../sonix-packer/sonix_player
cp sonix_launch ../sonix-packer/sonix_launch   # opcional/stock
cd ../sonix-packer && ./sonix_firmware_packer.sh --strip-debug-tools
```

Limites: `rootfs.squashfs <= 47,185,920 B`; nunca empacotar `r1.upt` no R3 Pro II (usar `r3proii.upt`/assets `R3PII/`). Aviso conhecido do packer: `sonix_launch` não instalado pelo script oficial.

## Validação em device (pendente, HiBy não montado na última checagem)

- Não montar `/run/media/lucas/HiBy` se ausente; se montado, copiar `r1.upt`/`sonix_player`, `sync`, conferir sha256 nos dois lados.
- R1: validar #1/#8 (Vol+/− navegam, Play/Pause e Power confirmam, toque, boot normal após reboot), #2 scroll rápido, #3 gesto/botão, #4/#5 Alternate lyrics/cantos, #6 botão Fila, #7 Metro/RageOS.
- R1 (480x800) e R3 Pro II (320x640/480x720): checar visual, toque, animação e ausência de regressões.

## Limitações / regras

- Preboot UI em inglês, depende de FreeType/fontes do resource, sem contagem regressiva no timeout, só reconhece `.rockbox` em cartão montável.
- Sem teste real de hardware nesta sessão; validação host + device.
- `/home/lucas/Projetos/hiby-sonix-ytm` intocado. Sem deps novas. Sem push.
