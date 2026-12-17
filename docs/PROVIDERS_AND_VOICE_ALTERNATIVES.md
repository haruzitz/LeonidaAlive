# Provedores de IA e Alternativas de Voz (Cloud & Open-Source / GitHub)

O **Leonida Alive** foi projetado com **política estrita de ZERO vozes robóticas do Windows (`SAPI` / `System.Speech`)**. Em vez de depender de uma única assinatura cara como o ElevenLabs, o mod unifica provedores Cloud (com planos gratuitos/generosos) e **motores open-source de ponta no GitHub** com qualidade equivalente ou superior ao ElevenLabs — incluindo clonagem de voz zero-shot em PT-BR e execução local opcional.

---

## 1. Política de Vozes: Por que NUNCA usar SAPI do Windows
- Vozes SAPI (`Microsoft Maria`, `Daniel`, etc.) quebram completamente a imersão de Roleplay.
- Todos os perfis de voz do Leonida Alive usam:
  1. **TTS Neural em Nuvem** (Gemini TTS, ElevenLabs, Inworld AI, OpenAI TTS),
  2. **TTS Open-Source Local / Self-Hosted** (Chatterbox TTS, Kokoro-82M, F5-TTS, Qwen3-TTS, Orpheus-TTS, XTTS-v2, PocketTTS, Piper), ou
  3. **Fallback Neural Gratuito sem Chave** (**Edge Neural TTS** via WebSocket neural — vozes brasileiras expressivas como `pt-BR-AntonioNeural`, `pt-BR-FranciscaNeural`, `pt-BR-ThalitaMultilingualNeural`).

---

## 2. Comparativo Completo de TTS (Substitutos do ElevenLabs)

| Motor | Tipo | Qualidade & Emoção | Suporte PT-BR | Clonagem `.wav` (Zero-Shot) | Custo / Hardware | Projeto GitHub / Referência |
|---|---|---|---|---|---|---|
| **Gemini TTS** (`gemini-3.8-flash-tts` / fallback `gemini-2.5-flash-preview-tts`) | Cloud | ★★★★★ Excelente; aceita direção de tom, sotaque e emoção por linha | Nativo excelente | Não (via prompt de estilo + 30+ vozes) | Cota gratuita no Google AI Studio (`AIza*` e `AQ.*`) + multi-chaves | Google AI Studio API |
| **Chatterbox TTS** *(Resemble AI)* | **Open-Source (MIT)** | ★★★★★ Rival direto do ElevenLabs, controle de emoção/exagero | Muito bom (multilíngue `Chatterbox-Multilingual`) | **Sim (5–10s de `.wav`)** | Grátis local; ~4–6 GB VRAM (ou API `chatterbox-tts-api`) | `resemble-ai/chatterbox` |
| **Qwen3-TTS** *(Alibaba)* | **Open-Source (Apache 2.0)** | ★★★★★ Ultra-natural, prosódia e streaming de baixa latência | Excelente (multilíngue incluindo PT) | **Sim (3s de `.wav`)** + Voice Design por texto | Grátis local; 0.6B/1.7B (~2–6 GB VRAM) | `QwenLM/Qwen3-TTS` |
| **F5-TTS** | **Open-Source (MIT)** | ★★★★★ Flow-matching extremamente natural e expressivo | Muito bom (checkpoints PT-BR comunitários) | **Sim (5–15s de `.wav`)** | Grátis local; ~4–6 GB VRAM | `SWivid/F5-TTS` |
| **Orpheus-TTS** | **Open-Source (Apache 2.0)** | ★★★★★ Baseado em Llama-3B, entonação humana com tags de emoção (`<laugh>`, `<sigh>`) | Bom (modelos multilíngues/fine-tunes) | **Sim (zero-shot)** | Grátis local; 3B (~6–8 GB VRAM ou GGUF) | `canopyai/Orpheus-TTS` |
| **Coqui XTTS-v2** | **Open-Source** | ★★★★☆ Muito expressivo e maduro em português | **Nativo oficial (`pt`) excelente** | **Sim (6s de `.wav`)** | Grátis local; ~4 GB VRAM (`coqui-ai/TTS` / `idiap/coqui-ai-TTS`) | `idiap/coqui-ai-TTS` |
| **Kokoro-82M (`Kokoro-FastAPI`)** | **Open-Source (Apache 2.0)** | ★★★★☆ Levíssimo (82M params), latência `< 150ms` | Suporte PT (`p` / `pt-br` com vozes `pf_dora`, `pm_alex`, `pm_santa`) | Mistura de embeddings | Grátis local; roda até em **CPU** (~1–2 GB RAM) | `hexgrad/kokoro` + `remsky/Kokoro-FastAPI` |
| **PocketTTS** *(Kyutai)* | **Open-Source (MIT)** | ★★★★☆ Focado em CPU ultraleve e streaming imediato | Inglês nativo / adaptável | **Sim** | Grátis local; **100% CPU**, ~200ms latência | `kyutai-labs/pocket-tts` |
| **Piper TTS** | **Open-Source (MIT)** | ★★★☆☆ Limpo e instantâneo (ONNX) | **Nativo (`pt_BR-faber`, `pt_BR-edresson`)** | Treino leve | Grátis local; **CPU mínima (< 100 MB RAM)** | `rhasspy/piper` |
| **Edge Neural TTS** | Cloud Grátis (sem API key) | ★★★★☆ Vozes neurais modernas | **Excelente (`Antonio`, `Francisca`, `Thalita`)** | Não | **100% gratuito sem cadastro** | Protocolo `edge-tts` |
| **ElevenLabs** | Cloud Pago | ★★★★★ Referência comercial | Excelente | Sim (Instant/Pro) | Assinatura / créditos | `elevenlabs.io` |
| **Inworld AI TTS** | Cloud | ★★★★★ Otimizado para NPCs de jogos em tempo real | Bom | Sim | Pay-as-you-go acessível | `inworld.ai` |
| **OpenAI TTS** (`gpt-4o-mini-tts`) | Cloud Pago | ★★★★☆ Muito claro com instruções de estilo | Muito bom | Não | Por caractere | `platform.openai.com` |

### Como o Leonida Alive integra qualquer projeto open-source acima sem pesar no GTA VI
Em vez de carregar PyTorch/CUDA dentro do `game_scarlett_master.exe` (o que competiria por VRAM com o GTA VI), todos os motores locais acima rodam como **servidores HTTP compatíveis com OpenAI `/v1/audio/speech`** (como `Kokoro-FastAPI`, `chatterbox-tts-api`, `xtts-api-server`, `F5-TTS-API`, `Qwen3-TTS-server`), inclusive podendo rodar em **outro PC na rede local (LAN)** ou na mesma máquina quando houver folga de VRAM.

Para **clonagem de voz customizada**, basta colocar arquivos `.wav` de 6–15 segundos em `plugins/LeonidaAlive/voices/custom/<nome_da_voz>/ref.wav` (ou importar pela aba **Vozes** da HUD/Dashboard), e o Daemon envia o áudio de referência automaticamente para o backend configurado (Chatterbox, F5-TTS, XTTS-v2, Qwen3-TTS ou upload ElevenLabs).

---

## 3. Comparativo de STT (Reconhecimento de Voz em PT-BR)

| Motor | Latência Média | Precisão PT-BR | Custo / Requisitos |
|---|---|---|---|
| **Groq Whisper (`whisper-large-v3-turbo`)** *(Recomendado)* | **200–450 ms** | ★★★★★ Excelente (inclusive gírias BR) | Cota gratuita generosa no Groq + multi-chaves |
| **OpenAI Whisper / `gpt-4o-mini-transcribe`** | 400–800 ms | ★★★★★ | Pago por minuto |
| **`whisper.cpp` Server** (`ggml-large-v3-turbo-q5_0`) | 350–900 ms (GPU) | ★★★★★ | 100% offline/grátis (`ggml-org/whisper.cpp`) |
| **`faster-whisper` / Speaches** | 250–600 ms | ★★★★★ | 100% offline compatível com API OpenAI (`speaches-ai/speaches`) |

---

## 4. Comparativo de LLMs e Roteamento por Papel (Role Routing)

| Provedor | Modelos Recomendados (2026) | Papel Ideal | Multi-Chaves & Cooldown |
|---|---|---|---|
| **Google AI Studio (Gemini)** | `gemini-3.1-flash-lite` (`v1beta` nativo ou `v1beta/openai`) | Diálogo principal, resumos, social/news | Sim (Pool nativo + `AIza*` / `AQ.*` + Auto-Discovery) |
| **Groq** | `openai/gpt-oss-20b`, `qwen/qwen3.8-27b` | STT (`whisper-large-v3-turbo`) + `fast_router` + fallback rápido | Sim (Pool + proteção `413 TPM` + Auto-Discovery) |
| **OpenRouter** | Diversos (`free` e pagos) | Fallback universal e modelos criativos | Sim |
| **DeepSeek** | `deepseek-chat` | Diálogo rico e construção de bios/fofocas | Sim + *Reasoning Guard* |
| **NVIDIA NIM** | `meta/llama-3.3-70b-instruct`, `qwen` | Alternativa gratuita com créditos NIM | Sim |
| **OpenAI** | `gpt-4.1-mini`, `gpt-4o-mini` | Diálogo consistente | Sim |
| **Ollama / LM Studio / llama.cpp** | `qwen3:8b`, `gemma3:12b`, `llama3.1:8b` | 100% offline / zero custo de API | Endpoint local `http://127.0.0.1:11434/v1` |
