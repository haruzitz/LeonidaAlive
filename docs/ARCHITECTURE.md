# Arquitetura Técnica — Leonida Alive

**Alvo:** GTA VI `1.0.2.1` (`game_scarlett_master.exe`) em Windows x64 sob **VISE 0.6+/0.7+** e **ViceHook** (compatível com os runners **VIctory, Bogdy, Clancy, Kelvaroq e VODKA**).

---

## 1. Visão Geral em 3 Camadas

1. **Camada 1 — `LeonidaAlive.asi` (C++20 / ABI VISE 1.7)**
   - Carregado por VISE / ViceHook sem jamais tocar ou substituir `xinput1_4.dll`.
   - Captura estado do mundo em **5 Hz** (jogador, câmera, clima, hora, zona, wanted, eventos de tiro/crime e até 24 NPCs próximos) e posição 3D do locutor em **60 Hz** durante fala ativa.
   - Reproduz áudio **PCM 24kHz 16-bit mono** em 3D espacial (pan estéreo relativo à câmera, atenuação de distância, filtro passa-baixa para oclusão por paredes) e extrai envelope RMS + razão espectral em **60 Hz** para dirigir **Lip-Sync Real** (boca/mandíbula e expressões faciais).
   - Renderiza a **Pílula Visual de Estado PTT** diretamente via `vise_host_api_v1::register_hud`, sem hook próprio de DirectX 12 (evitando conflitos com ReShade, OptiScaler e runners).
   - Executa ações de NPCs (`face_player`, `follow`, `enter_vehicle`, `attack`, `flee`, `wave`, `talk_gesture`) por máquina de estados no script fiber com alinhamento suave.

2. **Camada 2 — `leonida-daemon.exe` (Go — Zero GPU exigida por padrão)**
   - Processo local leve (~30 MB RAM), iniciado pelo `.asi` ou manualmente, servindo Named Pipe `\\.\pipe\LeonidaAliveIPC` e Dashboard Web/WebSocket em `http://127.0.0.1:8787`.
   - Captura microfone via Windows `winmm.dll` (16kHz PCM + VU meter 30Hz + VAD trim), isolando drivers de áudio USB/Bluetooth fora do processo do jogo.
   - Orquestra o **Pool Multi-Chaves** com criptografia **Windows DPAPI**, **Role Routing**, **Sentence Chunker PT-BR** (streaming LLM → TTS frase a frase), **Reasoning Guard** (anti-resposta vazia) e **Simulação de Mundo Vivo** (NPC↔NPC, rotinas, fofocas, LeonidaGram, Leonida News, SMS).
   - Persistência em **SQLite WAL + FTS5** com busca semântica híbrida (`BM25 + cosseno vetorial + recência + importância`) em `< 10 ms`.

3. **Camada 3 — Scripts Luau VISE (`scripts/*.luau`, estritamente `< 256 KB` por arquivo)**
   - `leonida_alive_hud.luau`: Painel interativo de 4 abas (`Numpad *`) via `vise.ui.on_menu`/`vise.ui.window` sincronizado por `vise.events`.
   - `leonida_alive_phone.luau`: Integração nativa ao celular do jogo via `vise.gameui.phone.app_add` (100% compatível com **vise-apps**, registrando **LeonidaGram**, **Leonida News** e **Contatos IA** sem conflito de ícones/slots).

---

## 2. Trade-offs e Decisões

- **Go vs Rust no Daemon:** Escolhido **Go** por concorrência nativa simples para SSE/WebSocket/failover em paralelo, binário único com assets embutidos (`go:embed`), zero CGO para SQLite (`modernc.org/sqlite`), compile rápido e baixo impacto em CPU/RAM.
- **HUD Híbrida (`register_hud` + `vise.ui` + `vise.gameui.phone` + Web `:8787`):** Evita conflitos de swapchain DX12 entre VISE, ReShade, OptiScaler e runners, mantendo feedback PTT sempre visível na tela, painel in-game completo e espelhamento total no 2º monitor/celular.
- **Teclas Padrão fora de `F1–F12`:**
  - `Numpad 0` (segurar): Push-to-Talk (PTT)
  - `Numpad *`: Abrir/Fechar Painel HUD
  - `Numpad -`: Chat por Texto Rápido
  - `Numpad 7`: Cancelar/Interromper fala atual

---

## 3. Pipeline de Baixa Latência (< 2s Time-to-First-Audio)

1. **Pré-aquecimento durante o PTT:** assim que o jogador aperta `Numpad 0`, o `.asi` envia `PTT_START` com o NPC alvo; enquanto o jogador ainda está falando, o daemon carrega bio, memórias recentes e relacionamentos.
2. **Prompts em Camadas:** diálogos normais usam `1.200–2.500 tokens` (nunca 12k tokens numa saudação), com Top-5 memórias selecionadas pela busca híbrida.
3. **Streaming LLM → TTS por Frase:** o `SentenceChunker` dispara a 1ª frase para o TTS assim que fecha a primeira sentença ou cláusula natural, enquanto o LLM continua gerando o restante.
4. **Reasoning Guard:** se um modelo de raciocínio devolver `content: ""` ou falhar (`429`, `413`, `5xx`), o pool marca o cooldown exato (`Retry-After` / `x-ratelimit-reset`) e troca automaticamente para a próxima chave/provedor em milissegundos.
