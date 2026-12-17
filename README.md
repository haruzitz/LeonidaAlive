# Leonida Alive v1.2.0 — Mundo Vivo & NPCs com IA para GTA VI (`1.0.2.1`)

Mod completo de **Mundo Vivo, Roleplay Social e NPCs com IA** para **GTA VI build `1.0.2.1`** em PC (**VISE 0.6+/0.7+** e **ViceHook** — compatível com runners **VIctory, Bogdy, Clancy, Kelvaroq e VODKA**, além de **MenyooDX12 + ViceMon** com `enable_overlay = false`).

## Novidades da `v1.2.0`
- **Zero Crash `0xC0000005` em Natives:** auditoria completa contra `natives.1.0.2.1.json`, circuit-breaker nativo por hash, validação `ENTITY::DOES_ENTITY_EXIST`, proteção de protagonistas/peds de missão e remoção de `PLAY_PED_AMBIENT_SPEECH_NATIVE` instável.
- **Pílula PTT & Legendas Win32 GDI+ Transparente (`enable_overlay = false`):** overlay glassmorphism escuro nativo no `LeonidaAlive.asi` com preview ao vivo do nome + gênero + profissão do NPC focado, barra de VU meter em tempo real ao segurar `Numpad 2`, estados (`Gravando...` → `Transcrevendo...` → `Pensando (ms)...` → `Falando...`) e legendas de 2–3 linhas sem crash DX12 `0x887A002B`.
- **Menu Escuro & Teclado Rápido via `ui_kit.luau`:** substituído 100% do `vise.gameui.page` branco por menus laterais escuros do VISE 0.7.1 (`Numpad 3` para as 4 abas e `Numpad /` para Chat por Texto com teclado livre + ações rápidas).
- **Gênero Real (1.492 Peds) & Seleção por Cone de Câmera:** tabela completa de hashes de peds do GTA VI `1.0.2.1` (`model_hash -> gênero real, idade, arquétipo`) + seleção priorizando mira e cone frontal da câmera (`cone_dot >= 0.55`).
- **TTS Anti-Mudo + Groq Reasoning Fix + Anti-Spam `worldsim`:** bloqueia atribuição automática de servidores TTS locais offline (`kokoro`/`piper`), prioriza **Gemini 3.8 TTS** combinando voz masculina/feminina com o gênero real do NPC, envia `reasoning_effort` + orçamento >= 1024 tokens em modelos reasoning da Groq, limita eventos ambientais a 1 a cada `90–180s` e compacta `leonida_alive:world_sim` estritamente `< 8 KB`.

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
