# Leonida Alive v1.3.0 — Mundo Vivo & NPCs com IA para GTA VI (`1.0.2.1`)

Mod completo de **Mundo Vivo, Roleplay Social e NPCs com IA** para **GTA VI build `1.0.2.1`** em PC (**VISE 0.6+/0.7+** e **ViceHook** — compatível com runners **VIctory, Bogdy, Clancy, Kelvaroq e VODKA**, além de **MenyooDX12 + ViceMon** com `enable_overlay = false`).

## Novidades da `v1.3.0`
- **Ciclo Anti-Zumbi do `leonida-daemon.exe`:** `--parent-pid` watchdog no Windows + `OP_SELF_SHUTDOWN` (`0x04`) com checagem de versão no handshake; o daemon nunca mais fica preso ao fechar o jogo ou atualizar o mod.
- **Voz + TTS Infalíveis:** timeout rígido de `10s` no TTS primário (`Gemini 3.8 TTS` com header `x-goog-api-key`) + fallback automático de `6s` para **Edge Neural TTS 2026** (`wss://api.msedgeservices.com/...` com MP3 decodificado em Go puro para PCM 24kHz) — se ambos falharem, exibe legenda + toast e retorna o estado para `idle` em `< 1s` (nunca trava em `PENSANDO...`).
- **NPC Para, Vira e Olha nos Olhos:** ao falar ou travar mira, o(s) NPC(s) pausam suavemente, viram e olham nos olhos do jogador com renovação contínua e liberação automática ao terminar ou se afastar `> 10m`.
- **HUD Barra Única Minimalista + Auto-Ocultar:** removida a pílula superior duplicada; apenas uma faixa glassmorphism discreta no rodapé, oculta automaticamente no Menu de Pausa, loading, cutscene, celular ou fora de foco, e com auto-fechamento após `12s` de inatividade ou `> 10m` — mais menu/chat fallback nativo GDI+ e log completo em `plugins/LeonidaAlive.log`.
- **Trava `Mouse2` (1-a-1) + Modo Grupo (`<= 8m`) + Continuidade NPC ↔ NPC:** suporte ao `PromptHub` no `Mouse2`, conversas em grupo onde outro NPC próximo participa na sequência, e continuidade direta ao entrar em conversas de rua.
- **"Olhos, Cérebro e Boca" + Visão Multimodal:** telemetria completa (protagonista, arma, cenário/atividade, velocidade, interior, combate), frame leve `384×216` JPEG enviado sob demanda ao Gemini, novas ações (`ligar_policia`, `dancar`, `tirar_foto`, `maos_ao_alto`) e **1 App Unificado `"Leonida Alive"`** no celular (`< 8 KB` no Event Bus).

## Teclas Padrão v1.2.0 (Totalmente Remapeáveis na HUD / Dashboard)
- `Numpad 2` *(segurar)* — Push-to-Talk (falar com o NPC na sua frente)
- `Numpad 3` — Abrir / Fechar Menu Escuro (`ui_kit.luau`, 4 abas)
- `Numpad /` — Abrir Chat por Texto Rápido & Teclado in-game
- `Numpad *` — Interromper fala atual / cancelar ação

## Dashboard Web (2º Monitor / Celular)
Enquanto o mod estiver rodando (ou ao executar `leonida-daemon.exe` diretamente), acesse:
`http://127.0.0.1:8787`

## Documentação & Créditos Open-Source
- [Arquitetura Técnica (Fase 1)](docs/ARCHITECTURE.md)
- [Protocolo IPC & VISE Event Bus](shared/proto/ipc_protocol.md)
- [Provedores de IA e Alternativas de Voz](docs/PROVIDERS_AND_VOICE_ALTERNATIVES.md)
- [Créditos e Licenças MIT de Terceiros](THIRD-PARTY.md)
