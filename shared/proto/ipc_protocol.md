# Protocolo IPC — Leonida Alive (`\\.\pipe\LeonidaAliveIPC`)

## 1. Transporte e Framing Binário
- **Transporte:** Windows Named Pipe duplex em modo byte (`\\.\pipe\LeonidaAliveIPC`), latência local ~0,1 ms.
- **Cabeçalho de Frame (9 bytes, Little-Endian):**
  - `offset 0..3` (`uint32`): `payload_len` (tamanho em bytes do payload após os 9 bytes; máx. 4 MiB).
  - `offset 4` (`uint8`): `opcode` (ver tabela abaixo).
  - `offset 5..8` (`uint32`): `corr_id` (ID de correlação de turno/requisição ou `0` para broadcast).

## 2. Opcodes de Controle (Payload UTF-8 JSON)

### ASI -> Daemon
| Opcode | Nome | Descrição |
|---|---|---|
| `0x01` | `HELLO_ASI` | Versão do plugin, ABI VISE, runner detectado e idioma inicial |
| `0x10` | `WORLD_SNAPSHOT` | Jogador, câmera (pos/heading), clima, hora, zona, wanted, NPC alvo e lista de NPCs próximos (até 24) |
| `0x11` | `WORLD_EVENT` | Evento imediato detectado no jogo (tiro, explosão, perseguição, briga, ajuda) |
| `0x12` | `PTT_START` | Jogador pressionou `Numpad 0`; inclui `target_npc` para pré-aquecimento de contexto |
| `0x13` | `PTT_STOP` | Jogador soltou `Numpad 0`; dispara fim de gravação + pipeline STT->LLM->TTS |
| `0x14` | `TEXT_CHAT` | Mensagem digitada pelo jogador (`Numpad -` ou Dashboard) |
| `0x15` | `CANCEL_SPEECH` | Jogador cancelou (`Numpad 7`) ou alvo morreu/sumiu |
| `0x16` | `CONFIG_PATCH` | Alteração de configuração vinda da HUD do jogo |
| `0x17` | `UI_COMMAND` | Ações da HUD/Celular (curtir post, comentar, enviar SMS, chamar aliado, editar memória, testar voz) |

### Daemon -> ASI
| Opcode | Nome | Descrição |
|---|---|---|
| `0x02` | `HELLO_DAEMON` | Versão do daemon, porta HTTP/WS (`8787`), estado do banco e config ativa |
| `0x20` | `HUD_STATE_PUSH` | Estado da pílula PTT (`idle|recording|transcribing|thinking|speaking|error`), nível VU (0..1), duração, latência ms, provedor, humor e legenda |
| `0x21` | `STT_RESULT` | Transcrição imediata da fala do jogador para exibir na tela antes da resposta do NPC |
| `0x22` | `NPC_ACTION_CMD` | Ordem estruturada para o fiber (`face_player`, `follow`, `enter_vehicle`, `attack`, `flee`, `wave`, `talk_gesture`, `cancel`) |
| `0x23` | `PHONE_SYNC` | Novos posts LeonidaGram, notícias Breaking News e SMS para os scripts Luau (`vise.gameui.phone`) |
| `0x24` | `KEY_HEALTH_PUSH` | Snapshot de saúde/cooldown/RPM das chaves para a aba Configurações |
| `0x25` | `WORLD_SIM_PUSH` | Resumo de NPCs próximos enriquecidos, pensamentos internos e grafo de fofocas |

## 3. Opcode de Mídia Raw (`0x80` `AUDIO_PCM_CHUNK` — Zero Base64)
Cabeçalho binário fixo de **20 bytes** seguido imediatamente pelos samples **PCM 16-bit signed little-endian, 24000 Hz, mono**:
- `0..3` (`uint32`): `speech_id`
- `4..7` (`uint32`): `npc_handle` (ou hash de entidade)
- `8..11` (`uint32`): `seq` (sequência do chunk, 0..N)
- `12..15` (`uint32`): `sample_rate` (padrão `24000`)
- `16..17` (`uint16`): `flags` (`bit 0 = EOF`, `bit 1 = cancel_previous`)
- `18..19` (`uint16`): `emotion_id` (`0=neutro, 1=alegre, 2=irritado, 3=assustado, 4=desconfiado, 5=apaixonado`)
- `20..end`: bytes PCM (`int16[]`)

## 4. VISE Event Bus (`.asi` <-> Scripts Luau)
- `leonida_alive:hud_state` -> atualiza store Luau da HUD
- `leonida_alive:phone_sync` -> alimenta `vise.gameui.phone` (`feed_post`, `message_send`, `notice`)
- `leonida_alive:world_sim` -> feed, notícias, fofocas e inspetor de NPCs na janela `vise.ui`
- `leonida_alive:key_health` -> telemetria de chaves e provedores
- `leonida_alive:cmd` -> comandos da UI Luau encaminhados pelo `.asi` ao daemon via `0x17 UI_COMMAND`
