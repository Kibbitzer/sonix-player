# PLAN — Sonix Player fork (Tartarus6 v1.3.4 + 139 commits)

Escopo: somente `/home/lucas/Projetos/sonix-player`. **Não tocar** `/home/lucas/Projetos/hiby-sonix-ytm`. Sem deps novas. Push autorizado pelo usuário nesta rodada somente para o fork `origin` (`Kibbitzer/sonix-player`, branch `main`); não tocar em `upstream`. Host Linux: `make host`, `make target`, `make check-abi`.

Estado: **2026-12-26**; atualizado **2026-12-27**. Base empacotada `cacd8b7` (Rev52 + preboot/sleeves/capas/home ease). **P0 (#2/#3 capas) e P0.3 implementados e entregues** (`64e0dee`, fork sincronizado, HiBy copiado). **P3 revisado pelo usuário (2026-12-27):** desistir da home RageOS; restaurar Metro como única home e remover a opção/caminho RageOS Home. **P1.1/P2.1/P2.2/P2.3/P3 implementados e testados localmente em 2026-12-27** (build host/target/check-abi OK, testes/smoke/check-languages OK; commit local; sem push/cópia device nesta rodada). **P4 implementado e testado localmente em 2026-12-27** (ytmdl job record/snapshot/cancel/remove/retry/clear, YTM download queue screen, album download action/state, i18n 42 INIs, test-ytmdl-queue; build host/target/check-abi OK; sem push/cópia device nesta rodada). **Correções P4 aplicadas e testadas localmente em 2026-12-27** (contadores derivados dos jobs em cancel/remove/retry/novo lote, aborto de download em remove, cache de salvos do álbum; regressões de sequência em test-ytmdl-queue/test-album-state; build host/target/check-abi OK). **P5 implementado e testado localmente em 2026-12-27** (fila editável auditada/reutilizada com teste playlist; tagwrite FLAC/MP3/M4A/Opus/Ogg/título/artista/álbum/ano/gênero/faixa/disco/capa atômica + editor no menu da faixa/player e biblioteca; Smart Mix offline pela biblioteca com 10–30 faixas, dedup/seed/prioridade, teste em biblioteca real escaneada/persistência/playlist salva; i18n 14 idiomas; build host/target/check-abi OK; sem push/cópia device). **Nova fila solicitada pelo usuário (2026-12-27), em ordem, após P1–P3:** P4 revamp da UI do YTM + fila de downloads + baixar álbum completo; P5 ports fáceis do repo `mr-f0xx/sonix-player-tempotec-v1` sem portar UI (fila editável, tag manager, Smart Mix offline); P6 investigar de novo delay de capas no now-playing; P7 podcasts expandidos (único item médio); P8 investigar USB do HiBy no rádio Chevrolet MyLink 2018 (PTP/UMS/iPod/outro). Nada dos itens difíceis do repo externo por enquanto. **Ajuste do usuário (2026-12-28):** completar somente até **P6**; **P7 adiado para outra hora**. Após terminar o build/commit do P6, **sincronizar com o HiBy (se montado; não montar/desmontar)** e então fazer somente a **pesquisa dos modos USB (P8)**, sem implementar firmware. **Novo pedido aprovado (2026-12-28): P9 — controle de temperatura de cor da tela (white balance) por software na UI existente.** **P9 implementado e testado localmente em 2026-12-28** (módulo colortemp com LUTs RGB565 e neutro no-op, aplicação nos flushes direto/rotacionado/visualiser/fbdev/host, slider em Configurações → Tela, persistência `[screen] color_temp`, i18n 14 idiomas, test-colortemp; build host/target/check-abi OK, check-languages OK; sem push/cópia device).

## Relatos novos para o ISSUES (registrar na execução)

- **#8 (complemento, 2026-12-26):** navegação do preboot funciona, mas selecionar Rockbox não inicia o Rockbox; sempre volta ao firmware Sonix.
- **#7 (complemento, 2026-12-27):** com tema **Metro** selecionado e a nova home do RageOS habilitada, a home RageOS aparece quebrada. Usuário pediu para **desistir da home RageOS** (não criar opção separada; remover/abandonar a home RageOS e manter somente a Metro).

## Ordem de prioridade

1. **P0 — Capas (concluído/entregue):** #2 lista com scroll rápido; #3 troca de faixa no player (gesto e botão); P0.3 prefetch em decode único.
2. **P1 — Preboot (delegado):** #1 mapa de teclas/toque; #8 menu inoperante em boot normal + Rockbox não inicia.
3. **P2 — Now Playing (delegado):** #4 ocultar capa no Alternate em lyrics; #5 cantos arredondados no Alternate; #6 botão Fila no layout padrão.
4. **P3 — Home (delegado):** #7 Metro de volta como única home; abandonar/remover a home RageOS.
5. **P4 — YTM:** revamp da UI atual; gerenciar fila de downloads; baixar álbum completo a partir da visualização do álbum.
6. **P5 — Ports fáceis (sem UI externa):** fila editável, tag manager, Smart Mix offline.
7. **P6 — Investigação capas (último item desta rodada):** delay grande no now-playing persiste; achar causa raiz antes de novo patch.
8. **P7 — Podcasts expandidos (ADIADO pelo usuário em 2026-12-28):** não executar nesta rodada; único item médio; adaptar na UI atual.
9. **P8 — Investigação USB (após P6):** executar depois do build/commit do P6 e da sincronização com o HiBy (sem montar/desmontar); HiBy conectado no USB do Chevrolet MyLink 2018 (PTP/iPod/UMS/alternativas); só pesquisa, sem implementar firmware.
10. **P9 — Temperatura de cor da tela:** controle de white balance por software (LUT RGB no caminho de display), persistido e ajustável nas Configurações.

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

## P3 — #7 Home Metro restaurada; abandonar/remover home RageOS

**Problema:** o toggle `[rageos] home_screen` mistura ordem/customização/aparência RageOS com a home; quando ativo substitui a home Metro. Novo relato (2026-12-27): com tema **Metro** selecionado e a nova home RageOS habilitada, a home RageOS aparece quebrada. O usuário pediu para **desistir da home RageOS** — não criar uma opção separada; remover/abandonar a home RageOS e manter somente a home Metro.

**Arquivos:** `sonix-player/src/gui/settings/rageos.{c,h}`, `sonix-player/src/gui/settings/appearance.c` (ou tela de settings adequada), `sonix-player/src/gui/shell/main_menu.{c,h}`, `sonix-player/src/gui/shell/gridpage.{c,h}`, `sonix-player/src/gui/shell/rageos_ui.h`, `sonix-player/src/gui/nowplaying/miniplayer.c` se afetar inset, `ISSUES.md` (registrar o relato), testes `test_rageos.c`/`test_home_text.c` e novo teste de home.

**Mudanças:**
- Remover a home RageOS como opção/seleção de UI: remover `HOME_SCREEN` da lista de toggles RageOS e qualquer seletor de home RageOS; `[rageos] home_screen` legado deve ser ignorado/migrado e não pode ativar layout RageOS.
- `main_menu.c`: remover o caminho de home RageOS; restaurar sempre a home Metro (ordem fixa `music, streaming, wireless, audiobooks, more, settings`, ícones/tema Metro, geometria/inset originais). Não aplicar cards, cores `rageos_ui.h`, ordem RageOS ou `[home] tiles` RageOS à home.
- `gridpage.c`/`main_menu`: eliminar ou desabilitar definitivamente o estilo RageOS de cards/bottom band/topbar; com tema Metro e outros toggles RageOS ligados, a home Metro deve renderizar correta e sem versão quebrada.
- Preservar as demais features RageOS (visualizador, quick settings, iPod mode, mini-player etc.) sem relação com a home; ajustar `rageos` settings/restore defaults e refresh de `main_menu`, `gridpage`, mini-player conforme necessário.
- Atualizar textos/i18n se remover opção; remover chaves de i18n da home RageOS apenas se não houver mais uso (manter 14 idiomas + mirror host se tocar INIs).
- Atualizar `test_rageos.c` (contagem/chaves/restore), `test_home_text.c` e adicionar teste de regressão: config limpa e config legada `[rageos] home_screen=1` mostram home Metro; tema Metro com qualquer toggle RageOS não mostra home RageOS quebrada; ausência da opção/seletor.

**Aceite:** home Metro é a única home; nenhum toggle/configuração ativa layout RageOS; tema Metro + toggles RageOS restantes não produz home quebrada; outras features RageOS continuam funcionando; relato registrado no `ISSUES.md`.

---

## P4 — Revamp da UI do YouTube Music + fila de downloads + baixar álbum completo

**Escopo:** melhorar a UI atual do YTM (`sonix-player/src/gui/streaming/ytmpage.c/.h`) dentro do visual/componentes existentes do Sonix; **não portar UI do repo TempoTec V1**. Incluir gestão da fila de downloads e ação explícita de baixar o álbum inteiro na tela de álbum.

**Problemas atuais:** `ytmpage.c` é uma página monolítica (~3.5k linhas); `ytmdl` tem fila fixa de até 256 jobs servida por um worker, mas `ytmdl_status()` só resume state/queued/total/done/failed/current/last_path; não há listagem de jobs, cancelamento/remoção/retry nem tela de fila. O menu de contexto de álbum chama `ytmdl_enqueue_album()`, mas a visualização de álbum não oferece ação principal “baixar álbum completo” com estado/progresso.

**Arquivos prováveis:** `sonix-player/src/system/streaming/ytmdl.c/.h`, `sonix-player/src/gui/streaming/ytmpage.c/.h`, `sonix-player/src/gui/nowplaying/trackmenu.c` (entrada da fila de downloads se fizer sentido), `sonix-player/assets` i18n (os 3 caminhos/idiomas usados pelo projeto), testes `tools/test_ytmdl*.c` e novo teste de UI/lógica.

**Mudanças:**
- Refatorar `ytmpage.c` em seções/componentes reutilizáveis do próprio app (home/Explore, busca, álbum/artista/playlist, biblioteca/favoritos, player/rodapé), mantendo navegação, tema, fontes, ícones, i18n e adaptação 480x800 / 320x640. Melhorar estados loading/vazio/erro, cabeçalhos, capas e ações (download, favorito, tocar, fila).
- Estender `ytmdl` com API de gestão observável: snapshot dos jobs (tipo track/álbum/playlist, título/artista/capa, estado queued/running/done/failed/stopped, progresso done/total, erro), ID de job e operações cancelar/remover da fila, retry de falha e limpar concluídos. Definir comportamento seguro para job ativo (cancelar via streamturn/abort sem corromper `.part`; remover só depois de parar) e para coleção (cancelar lote cancela próximos tracks; progresso por faixa). Manter limites/thread única e sem novas deps.
- Criar tela/menu de fila de downloads acessível pelo YTM (e opcionalmente pelo menu de contexto global do player), com lista rolável, status/progresso, ações por item e “limpar concluídos”; atualização periódica leve enquanto aberta (`ytmdl_status`/snapshot), sem bloquear UI.
- Na visualização de álbum, adicionar botão/ação principal “Baixar álbum completo” (e estado “baixando/baixado/parcial”, com confirmação se já houver arquivos), chamando `ytmdl_enqueue_album(album_id)` e refletindo na fila; manter consistência com menu de contexto. Evitar duplicar download do mesmo álbum/faixa.
- Textos novos nos 14 idiomas/mirror host conforme `python3 tools/check-languages.py`.
- Testes: estender `test_ytmdl` para snapshot, cancelar/remover/retry/limpar e álbum completo sem quebrar path/sidecars; `test_ytmdl-menu` para ação de álbum; compilar host/target e validar visual 480x800 e 320x640.

**Aceite:** YTM mantém identidade visual existente e fica navegável/legível; fila de downloads mostra ativos/queued/concluídos/falhos com cancelar/retry/limpar funcionando; álbum completo baixa todos os tracks com progresso e estado refletido na UI.

---

## P5 — Ports fáceis do repo `mr-f0xx/sonix-player-tempotec-v1` sem portar UI

**Escopo:** trazer lógica dessas 3 features adaptando à UI/estrutura atual do fork. Referência externa é GPL-3.0; não copiar telas/tema/layout do V1. Sem deps novas.

**Fontes externas de referência:** `sonix-player/src/system/tagmanager/{tagwrite,artsearch}.{c,h}`, `sonix-player/src/gui/tagmanager/tagmanager.*`, `src/library/genius*.{c,h}`, `src/gui/library/geniusui.*`, `src/library/listeningstats.*` (se necessário ao Smart Mix), `docs/tag-manager.md`, e lógica de fila editável em `playlist.c`/tela de fila externa.

**5.1 Fila editável:**
- Auditar o que já existe no fork: `trackmenu.c` já tem `queue_screen`, seleção, `queue_remove_cb`, drag/reorder com `playlist_move()`; `playlist.c` já tem `playlist_remove()` e `playlist_move()`. Comparar com o externo e portar só os comportamentos faltantes (ex.: long-press para remover/reordenar, inserir/remover faixa individual, persistência/undo se existir, feedback de posição), reutilizando `queue_screen`/`playlist.c` e tema atual.
- Não trocar a UI da fila; no máximo ajustar gestos/feedback/estado para paridade funcional. Testes de `playlist_move/remove` e host UI se possível.

**5.2 Tag manager:**
- Portar o núcleo de leitura/escrita de tags do externo (`tagwrite.c` + adaptação ao `metadata.c`/`oggtags.c` local): FLAC, MP3/ID3, M4A/AAC, Opus/Ogg; campos título/artista/álbum/ano/gênero/faixa/disco, capa embutida, escrita atômica/segura (arquivo temporário + rename, backup/erro sem corromper), limites de tamanho e preservação de dados desconhecidos. Avaliar `artsearch.c` (busca de capa online) como parte opcional isolada; se portar, respeitar timeout/erro e cache local.
- Criar UI de edição adaptada aos componentes existentes (acessível pelo menu da faixa/arquivo na biblioteca/player), com confirmação, teclado na tela, validação e atualização da biblioteca/cache de capas. Sem editor de temas/estilo V1.
- Testes host com arquivos de sample FLAC/MP3/M4A/Opus/Ogg: round-trip de tags, UTF-8/Shift-JIS quando suportado, falha/arquivo somente leitura, atomicidade e leitura pelo scanner local.

**5.3 Smart Mix offline:**
- Portar `genius.c/.h`, `geniusdb.*`, `geniusbuild.*` (e módulo de stats somente se o algoritmo depender) para o banco/estrutura de biblioteca local: índice `.local/genius.db` (ou caminho equivalente local), candidatos por gênero/artista/álbum/ano, geração de 10–30 faixas, salvar como playlist local, limites de biblioteca grande, tudo offline sem rede.
- Integrar entrada na UI existente (menu de música/playlists), adaptada ao visual atual, com loading/cancelar e feedback; sem copiar tela externa. Reusar `playlists.c`/`library` para salvar.
- Testes host para geração/dedup/limites/seed/determinismo, biblioteca vazia/pequena/grande, persistência do DB e playlist salva.

**Aceite:** paridade funcional das 3 features na UI atual; nenhum arquivo/tema/layout do V1 copiado; build/testes passam; sem novas dependências.

**Correções pós-revisão P5 (2026-12-27):** MP4 deixa de assumir caixa `free` adjacente e reescreve `stco`/`co64` para caixas intermediárias arbitrárias; Ogg/Opus preserva imagens não-frontais (substitui só `front`/legado), valida framing Vorbis/pacote de setup e recusa pacote extra na página de comentário Opus; ID3v2.3 grava `TYER` (v2.4 `TDRC`); Smart Mix usa gênero/ano do seed sem álbum, gera/cancela fora da thread de UI com loading/cancelar e substitui a playlist salva de forma segura (playlist antiga preservada em falha); editor de tags confirma e grava em background. Regressões adicionadas em `tools/test_tagwrite.py` (MP4 não adjacente/`co64`/adjacente, Ogg não-frontal/Vorbis, `TYER`, samples reais via ffmpeg quando presente) e `tools/test_smartmix.c` (seed sem álbum, cancelamento, replace seguro, scanner/leitura real de MP3/FLAC/M4A/Opus/Ogg via ffmpeg quando presente). `make test-tagwrite`, `make test-smartmix`, `make test-playlist-edit`, builds e smoke host verificados localmente; device pendente.

---

## P6 — Investigação do delay de capas no Now Playing (regressão persistente)

**Relato do usuário (2026-12-27):** problema de carregamento das capas no now-playing **continua**, com delay muito grande. P0/P0.3 já entregues (`64e0dee`) — não aplicar patch às cegas; diagnosticar primeiro com medição.

**Hipóteses a verificar:** prefetch ainda não executa/é vencido por lista/warm/backdrop, ou roda em prioridade baixa demais; preview/full não está publicado em cache no tamanho certo; caminho de botão ainda pede decode full; `ytmcache`/streaming ou capas de fontes diferentes geram chaves/cache miss; worker bloqueado em decode grande/blur/backdrop; geração/epoch descarta vizinho bom; cache de miniaturas não é compartilhado entre player/lista/Sleeves; device lento/memória/armazenamento; delay de I/O do cartão ou cache vazio após boot.

**Arquivos:** `src/gui/nowplaying/player.c`, `coverloader.{c,h}`, `cover.{c,h}`, `src/gui/library/medialist.c`, `src/system/streaming/ytmcache.c` (se fonte streaming), testes `test_cover_warmup.c`/`test_coverloader.c`/`test_medialist-window.c`.

**Passos:**
- Adicionar instrumentação opcional/diagnóstico (log leve atrás de flag/debug) com timestamps por etapa: evento de troca → request → entrada na fila → início decode → fim decode → escala/cache → aplicação visual; identificar quantas vezes a mesma fonte decodifica e quanto tempo fica na fila. Medir gesto vs botão, faixa local vs YTM, cache vazio vs quente, com tela ligada e durante lista/Sleeves.
- Reproduzir no R1 (e host se possível) em cenário controlado; comparar com o estado do `64e0dee` e verificar cache/arquivos reais e prioridades do worker. Confirmar se `coverloader_request_player`/`coverloader_prefetch_player`/`coverloader_request_player_neighbour` estão sendo chamados e se `coverloader_take`/promoção chega no frame certo.
- Com causa raiz provada, corrigir no ponto certo (prioridade coerente, cancelar/descartar trabalho obsoleto, não bloquear animação em full/backdrop, cache/key corretos, reutilizar preview) e adicionar teste de regressão que reproduza o atraso. Evitar nova rodada de otimização sem evidência.

**Aceite:** relatório de medição com gargalo identificado + correção com evidência antes/depois em device; troca de faixa (gesto e botão) mostra capa em cache imediatamente e full em tempo aceitável; nenhuma regressão em lista/backdrop.

**Resultado P6 (2026-12-28, local; device não testado):** **Status: parcial — aceite de device bloqueado.** Evidência de tempo disponível apenas em host (medições abaixo, com `test_coverloader`/`test_cover_warmup`); o critério de aceite de delay em device (R1, gesto vs botão, local vs YTM) **não** foi validado. `SONIX_COVER_TRACE` deve ser rodado no hardware antes de declarar P6 fechado. instrumentação leve `SONIX_COVER_TRACE` adicionada em `coverloader.c` (timestamps monotônicos de request, queue/start/done do prefetch, preview_ready/take, cover_ready/backdrop_ready). Gargalo de agendamento identificado no worker: o prefetch do próximo/anterior rodava depois de `album_job` e de `next_pending()` (todas as linhas `list_window` pendentes, inclusive de página de lista já oculta cujos timers foram pausados); em troca rápida/lista com decodes lentos o prefetch da faixa vizinha ficava na fila por trás de decodes antigos e a troca seguinte caía em decode frio. Corrigido no worker: `next_prefetch_locked()` agora é atendido antes de album/lista/saver/warm (após player/neighbour/transição, que continuam à frente). Regressão em `tools/test_coverloader.c` exercita o seletor real do worker (`worker_pick_locked`) e verifica prefetch antes de álbum/lista/saver/warm, com player/vizinho à frente. Medição host (`test_cover_warmup`): hit do player cover pré-aquecido ~5,2 ms vs decode frio ~9,0 ms; preview em cache ~0,28 ms; `test_coverloader` 36 checks OK. Device (R1) não disponível nesta sessão: sem medição/validação em hardware; permanece validar `SONIX_COVER_TRACE` no R1 (gesto vs botão, local vs YTM).

---

## P7 — Podcasts expandidos (ADIADO em 2026-12-28 — não executar nesta rodada)

**Status:** adiado pelo usuário para outra hora; manter especificação abaixo como backlog.

**Escopo:** portar do repo externo apenas os recursos de podcasts ainda ausentes no fork, adaptando à UI atual (`podcastpage.c`/`podcastcard.c`), sem UI V1 e sem outros itens médios (Jellyfin/Subsonic/WebDAV/SoundCloud/DLNA/etc.).

**Estado local já existente:** `podcast.c/h`, `podcastrss`, `podcastsubs`, `podcastdl`, `podcastcache`, `podcaststate`, `podcastopml`, `podcastpage`, `podcastcard`; já há assinaturas, catálogo Podcast Index, trending, downloads/cache, OPML, marcação ouvido/não ouvido, velocidade, progresso/resume, filtros e reprodução. Fazer auditoria de paridade contra o externo antes de portar.

**Referências externas:** `sonix-player/src/system/streaming/{podcastcatcher,podcastcatcherworker,podcastcatcher_internal,podcastbookmark,podcastplayed,podcastdl,podcastrss,podcastsubs}.{c,h}`, `src/gui/streaming/podcastpage.*`, `podcastsaved.*`.

**Mudanças prováveis (confirmar gap):**
- Bookmarks de episódios (vários pontos por episódio, nome, ir para bookmark no player) e estado ouvido/não ouvido/posição sincronizado entre catálogo, cartão e arquivo baixado.
- Offline podcast catcher: assinatura/feed automático (`feeds.txt`/config) que baixa episódios novos para o cartão, com limite de armazenamento, retenção/remoção e política de dados/Wi-Fi; worker em baixo consumo/segundo plano.
- Catálogo com fallback keyless (ex.: Apple directory) além/opcional ao Podcast Index; busca/tendências/região se faltar; importar/exportar OPML já existente deve permanecer compatível.
- Integrar tudo na página/cartão de podcasts existentes (botões/menus/estados adaptados ao tema local), sem copiar layout externo. Textos novos nos 14 idiomas/mirror host.
- Testes host: bookmarks round-trip, estado ouvido/resume, parser feed/catcher com limite/retenção, dedup de episódios, fallback de catálogo e regressões de OPML/download; compilar host/target e smoke visual.

**Aceite:** recursos expandidos funcionam na UI atual sem regressão dos podcasts existentes; sem outros itens médios; sem deps novas.

---

## P8 — Investigação USB do HiBy no Chevrolet MyLink 2018 (somente pesquisa)

**Ordem (usuário, 2026-12-28):** executar somente após fechar build/commit do P6 e sincronizar com o HiBy **se já montado** (não montar nem desmontar). Só pesquisa; não implementar firmware.

**Objetivo:** descobrir se, e como, o HiBy (R1 e/ou R3 Pro II) pode conectar no USB do rádio Chevrolet MyLink 2018 para escutar música. **Não implementar firmware nesta rodada.** Entregar relatório de viabilidade com evidências, riscos e esforço.

**Perguntas/protocolos a investigar:**
1. **USB Mass Storage (UMS) gadget:** o SoC/porta USB do HiBy suporta papel de dispositivo (UDC/configfs) e expor o cartão SD/uma pasta de música como LUN somente leitura? O MyLink 2018 indexa USB UMS? Testar coerência FAT/cache e coexistência com o player local.
2. **MTP/PTP:** confirmar se o MyLink aceita MTP ou PTP para música (PTP geralmente é foto; MTP pode não ser suportado). Viabilidade de gadget MTP/PTP no kernel atual.
3. **Modo iPod/iAP sobre USB:** pesquisar como o MyLink reconhece iPod (iAP1/iAP2, USB audio + protocolo Apple), se exige chip de autenticação/acessório Apple e se é viável emular no HiBy; provável bloqueio por autenticação/driver proprietário — documentar evidência.
4. **USB Audio Class (UAC) / USB DAC:** verificar se o MyLink funciona como host de áudio USB (recebe som de um DAC/fonte) ou só lê arquivos; se não, descartar. Verificar também modo USB atual do firmware HiBy (carga/ADC/modo stock).
5. **Alternativas:** Bluetooth A2DP do HiBy para o MyLink (se o rádio tiver BT), AUX/entrada analógica, adaptador USB-C/3.5, ou leitor USB separado — comparar com custo/qualidade.

**Passos mínimos:** inspecionar kernel/config do HiBy no repo/firmware (módulos gadget, UDC, configfs, script de init USB, USB PID/VID atual); consultar manual/especificações do MyLink 2018 e relatos de compatibilidade; se possível, teste passivo de enumeração/descritores no host ou no carro sem gravar firmware; registrar comandos/arquivos analisados. Nunca alterar partições/firmware nesta fase.

**Aceite:** documento em `PLAN.md`/relatório (e `ISSUES.md` se virar issue) com matriz de protocolos × suporte do HiBy × suporte do MyLink, recomendações (ex.: UMS read-only, Bluetooth, ou “inviável”), bloqueios técnicos e próximo passo proposto.


**Relatório P8 (2026-12-28, somente pesquisa; nenhum firmware alterado):**

Evidências locais (`sonix-player/src/system/device/usb.c`, `sonix-player/src/system/audio/usbdac.c`, `sonix-player/src/system/bluetooth/bluetooth.c`): o HiBy já implementa papel USB device via configfs `android0` com `mass_storage.0` (LUN único, `ro=0`, `removable=1`, exporta o dispositivo bruto do cartão após desmontar/parar player; VID `0x32BB` PID `0x0101`, INQUIRY "HiBy <modelo> U-DISK"); ADB usa o mesmo gadget combinado. Modo DAC é UAC gadget `uac_sa.a` (o HiBy é **sink** USB audio, recebe som do host; não é fonte/host). A2DP source existe via bluealsa (códigos SBC/AAC; opções para conectar caixa/headset). Não há função MTP/PTP/iPod no kernel/repo. Manual GM 2018 (Chevrolet Infotainment): porta USB toca arquivos de USB Mass Storage (MSC) e, em alguns modelos, também MTP/iPod/iPhone; HDD não suportado; limites ~5.000 arquivos/15 níveis; Android Auto/CarPlay via USB; MyLink 2018 tem Bluetooth (A2DP source do celular) e AUX 3.5 mm.

| Protocolo | HiBy (R1/R3 Pro II) | MyLink 2018 | Viabilidade |
|---|---|---|---|
| UMS/MSC (device) | Sim, gadget configfs mass_storage já no firmware (1 LUN, FAT do cartão; modo atual exporta cartão inteiro, sem LUN de pasta/ro) | Sim, é o modo principal de música USB (USB MSC no manual GM) | **Alta** — plugar HiBy em modo armazenamento já tende a funcionar; cuidado: cartão inteiro visível, player para/desmonta; FAT32, raiz, limites 5k/15 níveis; pasta/LUN ro exigiria firmware futuro |
| MTP | Não (sem função MTP no kernel/repo) | Alguns modelos GM 2018 citam MTP | **Baixa** — exigiria gadget MTP no kernel |
| PTP | Não (sem função PTP) | PTP é foto; música não | **Inviável** para música |
| iPod/iAP | Não; emular iAP exige protocolo/autenticação Apple e chip/driver proprietário | Sim em modelos com iPod/iPhone (cabo Apple) | **Inviável** sem engenharia reversa/autenticação |
| UAC/USB DAC | Sim como **sink** (DAC); não como fonte | Porta USB é host/leitor (não recebe áudio de DAC como fonte de música; Android Auto é outro protocolo) | **Inviável** como fonte de áudio |
| Bluetooth A2DP | Sim, A2DP source (bluealsa) | Sim, BT com A2DP (fonte típica: celular) | **Média/Alta** — parear HiBy como fonte; validar perfil/pareamento no carro |
| AUX 3.5 mm / USB-C→3.5 | Sim (saída analógica) | Sim (AUX) | **Alta** — sempre funciona, sem controle pelo rádio |

Recomendação: testar primeiro UMS atual (modo armazenamento do HiBy, cartão FAT32 com música na raiz, sem tocar no firmware) e Bluetooth A2DP; AUX como fallback garantido. Próximo passo (se quiser UMS mais seguro): no futuro expor LUN somente leitura de uma pasta/partição dedicada e/ou VID/PID/inquiry amigável ao MyLink, com o player podendo tocar enquanto exporta — requer mudança de firmware, fora desta rodada.

---

## P9 — Controle de temperatura de cor da tela (white balance)

**Pedido (2026-12-28):** adicionar controle de temperatura de branco/cor da tela.

**Realidade do hardware (R1):** backlight é PWM de canal único (LED branco, `/sys/class/backlight/backlight_pwm0/brightness`); o driver do painel (`sonix-packer/assets/R1/module_driver/lcd_lg35583.ko`) não expõe gamma/color sysfs. Sem RGB no backlight, o caminho viável é transformação de cor por software no framebuffer RGB565.

**Escopo:** implementar controle de temperatura por software no caminho de display, aplicado a toda a UI/imagens, com slider nas Configurações (Tela) e persistência. Não alterar kernel, painel, firmware ou dependências. Preboot, logo de boot, tela de carga e capturas diretas fora do display LVGL ficam fora desta rodada (documentar se houver fácil extensão).

**Arquivos prováveis:** `sonix-player/src/main.c` (flush/buffers: `fb_pan_flush_cb`, blits rotacionados 90/180/270, fallback fbdev, visualiser/staging), `sonix-player/src/gui/settings/settings.c` (slider/valor na seção Tela), `sonix-player/src/system/device/brightnessschedule.{c,h}` ou módulo novo em `src/system/device/` para estado/LUT/cálculo, config `[screen] color_temp`, i18n 14 idiomas/mirror host, Makefile/testes.

**Mudanças:**
- Criar módulo leve de cor (ex.: `colortemp.{c,h}`): valor persistido em `[screen] color_temp` (ex.: 0–100 mais quente→mais frio, ou mired/K com neutro no centro; default neutro sem custo), cálculo de LUTs por canal para RGB565 (R5/G6/B5) em pequena tabela, aplicar apenas quando fora do neutro. Manter neutro como no-op exato (sem perda de cor).
- Aplicar a transformação em todos os caminhos de saída do display: área suja unrotated (direct/flip, sem transformar duas vezes nem afetar sincronização das páginas), blits 90/180/270, modo visualiser/staging, e fallback fbdev (flush próprio ou pós-processamento da área). Atualizar/capturar screenshots coerente se aplicável. Garantir que crops/overlays/backlight continuem corretos.
- UI: slider/linha em Configurações → Tela com preview imediato e valor persistido (config salva); texto/notas traduzidos. Opcional: aplicar junto do brilho automático apenas se trivial; não obrigatório.
- Custo: transformação só em área suja e somente fora do neutro; medir no host e R1 para não derrubar FPS do player/visualiser. LUTs pré-calculadas na mudança do slider, reutilizadas por frame.
- Testes: teste host do mapeamento/LUT (neutro = identidade; quente/frio coerentes; limites 0/100; clamp RGB565; config round-trip; slider/estado se harness existir); estender smoke/testes de display aplicável; `make host`, `make target`, `make check-abi`, `python3 tools/check-languages.py`, `git diff --check`, smoke headless exit 124.
- Sem push/cópia device nesta rodada; validação visual real no R1 fica pendente quando montado (não montar/desmontar).

**Aceite:** slider funcional em Configurações → Tela, efeito imediato em toda a UI sem reiniciar, valor persiste após reboot, neutro não altera pixels, sem regressão perceptível de FPS/toque; build/testes passam; kernel/firmware intocados.

---

## P9.1 — Refinar granularidade da temperatura de cor (white balance)

**Pedido (2026-12-28):** reduzir o range do controle de temperatura de cor para 1/3 do atual, focado no centro neutro (clamping das extremidades), para aumentar granularidade; e adicionar opção extra, habilitada por toggle, para ajustar canais R, G e B individualmente.

**Escopo:** alterar apenas o módulo/UI existente de P9 (`colortemp.{c,h}`, settings Tela, i18n, testes). Sem mudanças de kernel/firmware/dependências.

**Mudanças:**
- Redefinir range persistido `[screen] color_temp` para escala reduzida (1/3 do range atual) com neutro no centro e clamp dos extremos; manter compatibilidade/backward com valores antigos (migrar/clamp) ou documentar reset.
- Aumentar granularidade do slider (passo menor) e preview imediato.
- Adicionar toggle (ex.: `color_temp_advanced`/`color_temp_rgb`) em Configurações → Tela para habilitar ajuste individual de R/G/B.
- Quando toggle ativo, mostrar 3 sliders/campos R/G/B (0–100 ou offset) com preview e persistência (`[screen] color_temp_r/g/b`), aplicando LUT por canal; quando desativo, usar apenas temperatura global e ignorar/ocultar os canais.
- Manter neutro global e neutro RGB como no-op exato; recalcular LUTs ao mudar qualquer valor.
- i18n 14 idiomas + mirror host; testes host para range/clamp/migração/toggle/Round-trip RGB; build/test/smoke.

**Aceite:** slider global mais fino e centrado; toggle ativa ajuste RGB individual com preview/persistência; neutro continua no-op; sem regressão de FPS/UI; build/testes passam.

---

## P10 — Simplificar UI do preboot (estilo TTY/bootloader antigo)

**Pedido (2026-12-28):** refazer a UI do preboot com visual mais simples, estilo TTY/bootloader Android antigo tradicional. Navegação com Vol Up/Down, seleção com Power ou Play/Pause.

**Escopo:** alterar apenas a tela/mensagem/fluxo do preboot existente (`src/system/device/preboot.c` e módulos de input/display associados), sem mudar a lógica de boot/selector de Rockbox já implementada. Sem novas dependências, kernel/firmware intocados.

**Mudanças:**
- Substituir UI gráfica atual do preboot por tela texto simples (TTY): fundo preto, texto monoespaçado, cursor/destaque simples, sem animações/ícones pesados.
- Layout mínimo: título curto, lista de opções (Sonix / Rockbox / talvez recovery), instrução de teclas, timeout curto.
- Mapear Vol Up/Down para navegar, Power ou Play/Pause para selecionar; manter fallback de teclas existentes se necessário.
- Manter timeout e seleção padrão (Sonix) segura; logar escolha.
- Textos curtos e tradução se aplicável; evitar i18n complexa se preboot rodar antes de montar recursos.
- Testes host/device: build host/target/check-abi, smoke preboot, validação manual no R1 quando montado; sem push.

**Aceite:** preboot simples estilo TTY, navegação Vol Up/Down e seleção Power/Play-Pause funcionando, sem regressão no boot normal/Rockbox, build/testes OK.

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
