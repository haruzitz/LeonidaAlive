# Leonida Alive — Mundo Vivo & NPCs com IA para GTA VI (`1.0.2.1`)

Mod completo de **Mundo Vivo, Roleplay Social e NPCs com IA** para **GTA VI build `1.0.2.1`** em PC (**VISE 0.6+/0.7+** e **ViceHook** — compatível com runners **VIctory, Bogdy, Clancy, Kelvaroq e VODKA**).

## Destaques
- **Push-to-Talk Instantâneo com Feedback Visual Real:** pílula sempre visível durante a interação (`Gravando...` com VU meter → `Transcrevendo...` → `NPC pensando...` com ms e provedor → `Falando...` com legenda sincronizada + humor). Nunca deixa o NPC mudo silenciosamente.
- **Baixa Latência (< 2s até a 1ª palavra):** pré-aquecimento de contexto durante o PTT, prompts compactos em camadas (1.200–2.500 tokens), busca semântica híbrida SQLite (FTS5 + vetores) e streaming **LLM → TTS frase a frase**.
- **Motor Multi-IA com Pool de Múltiplas Chaves:** cadastre quantas chaves quiser por provedor (Google AI Studio Gemini, Groq, OpenRouter, DeepSeek, NVIDIA NIM, OpenAI, Ollama/LM Studio/Custom) com rotação automática e cooldown exato (`Retry-After` / `429` / `413` / *Reasoning Guard*).
- **Vozes Neurais & Clonadas + Áudio 3D + Lip-Sync Real:** Gemini TTS, ElevenLabs, Inworld, OpenAI, Edge Neural TTS, Piper, **Kokoro-FastAPI, Chatterbox TTS, Qwen3-TTS, F5-TTS, Orpheus-TTS e PocketTTS** — com gerenciador de vozes customizadas (`.wav`) e **ZERO vozes SAPI do Windows**.
- **Mundo Vivo & Roleplay Completo:** conversas espontâneas NPC↔NPC, memórias persistentes, rotinas, relacionamentos (amizade/confiança/medo/romance), ações alinhadas no mundo, **LeonidaGram** (rede social), **Leonida News** (notícias dinâmicas), **Grafo de Fofocas** e integração nativa no celular via `vise.gameui.phone` (compatível com **vise-apps**).
- **Compatibilidade Limpa:** nunca substitui `xinput1_4.dll` do VISE; teclas padrão fora de `F1–F12`; PT-BR nativo de primeira classe (`locales/pt-BR.json`).

## Teclas Padrão v1.1.0 (Totalmente Remapeáveis na HUD / Dashboard)
- `Numpad 2` *(segurar)* — Push-to-Talk (falar com NPC alvo/próximo)
- `Numpad 3` — Abrir / Fechar HUD completa (4 abas)
- `Numpad /` — Abrir Chat por Texto Rápido in-game (`Enter` envia, `Esc` fecha)
- `Numpad *` — Interromper fala atual / cancelar ação

## Dashboard Web (2º Monitor / Celular)
Enquanto o mod estiver rodando (ou ao executar `leonida-daemon.exe` diretamente), acesse:
`http://127.0.0.1:8787`

## Documentação
- [Arquitetura Técnica (Fase 1)](docs/ARCHITECTURE.md)
- [Protocolo IPC & VISE Event Bus](shared/proto/ipc_protocol.md)
- [Provedores de IA e Alternativas Open-Source ao ElevenLabs](docs/PROVIDERS_AND_VOICE_ALTERNATIVES.md)

## Build & Validação
```powershell
.\tools\build.ps1
```
Compila `LeonidaAlive.asi` (C++20 via Zig), `leonida-daemon.exe` (Go), executa testes unitários C++ e Go, valida todos os scripts `.luau` (< 256 KB) com o validador oficial do VISE 0.7.1 e empacota `dist/LeonidaAlive-v1.1.0.zip`.
