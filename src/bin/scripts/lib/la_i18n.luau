--!strict
-- Leonida Alive v1.1.0 i18n module (PT-BR first-class + EN-US)

local M = {}

local STRINGS: { [string]: { [string]: string } } = {
    ["pt-BR"] = {
        title = "Leonida Alive v1.1 — Mundo Vivo & IA",
        tab_settings = "1. Configs & Saúde APIs",
        tab_voices = "2. Vozes",
        tab_citizens = "3. Cidadãos & Memórias",
        tab_world = "4. Mundo Vivo & Roleplay",
        density = "Densidade de Vida da Cidade (%)",
        ambient_voice = "Vozes 3D em Conversas Espontâneas de Rua (NPC <-> NPC)",
        test_mic = "Testar Microfone (2s)",
        refresh_apis = "Atualizar Saúde das APIs",
        dashboard_hint = "Dashboard Web / Detectar Modelos: http://127.0.0.1:8787",
        shortcuts_hint = "Atalhos: Numpad 2 (PTT) | Numpad 3 (HUD) | Numpad / (Chat Texto) | Numpad * (Cancelar)",
        zero_sapi_note = "Zero vozes SAPI do Windows: apenas Gemini 3.8 TTS, ElevenLabs, Inworld, Kokoro, Chatterbox, Qwen3, Piper & Edge Neural.",
        no_keys = "Nenhuma chave sincronizada ainda. Adicione chaves no Dashboard :8787.",
        no_npcs = "Nenhum cidadão registrado ainda. Segure Numpad 2 perto de um NPC.",
        sim_event = "Simular Evento de Rua",
        add_mem_btn = "+ Memória",
        cycle_voice_btn = "Trocar Voz",
        open_chat_btn = "Digitar Texto (Numpad /)",
        quick_hi = "Falar: 'E aí, tudo tranquilo?'",
        quick_car = "Pedir: 'Entra no carro comigo!'",
        app_social = "LeonidaGram",
        app_news = "Leonida News",
        app_contacts = "Contatos IA",
        breaking = "URGENTE • Leonida News",
        new_sms = "Nova mensagem",
        like = "Curtir",
        close = "Fechar",
        call_ally = "Chamar Aliado",
    },
    ["en-US"] = {
        title = "Leonida Alive v1.1 — Living World & AI",
        tab_settings = "1. Settings & API Health",
        tab_voices = "2. Voices",
        tab_citizens = "3. Citizens & Memories",
        tab_world = "4. Living World & RP",
        density = "City Life Density (%)",
        ambient_voice = "3D Voices in Street Chatter (NPC <-> NPC)",
        test_mic = "Test Microphone (2s)",
        refresh_apis = "Refresh API Health",
        dashboard_hint = "Web Dashboard / Auto-Discover Models: http://127.0.0.1:8787",
        shortcuts_hint = "Hotkeys: Numpad 2 (PTT) | Numpad 3 (HUD) | Numpad / (Text Chat) | Numpad * (Cancel)",
        zero_sapi_note = "Zero Windows SAPI voices: Gemini 3.8 TTS, ElevenLabs, Inworld, Kokoro, Chatterbox, Qwen3, Piper & Edge Neural only.",
        no_keys = "No keys synced yet. Add keys in Dashboard :8787.",
        no_npcs = "No citizens tracked yet. Hold Numpad 2 near an NPC.",
        sim_event = "Trigger Street Event",
        add_mem_btn = "+ Memory",
        cycle_voice_btn = "Switch Voice",
        open_chat_btn = "Type Text (Numpad /)",
        quick_hi = "Say: 'Hey, how is it going?'",
        quick_car = "Ask: 'Hop in the car!'",
        app_social = "LeonidaGram",
        app_news = "Leonida News",
        app_contacts = "AI Contacts",
        breaking = "BREAKING • Leonida News",
        new_sms = "New message",
        like = "Like",
        close = "Close",
        call_ally = "Call Ally",
    },
}

function M.t(lang: string, key: string): string
    local tbl = STRINGS[lang] or STRINGS["pt-BR"]
    return tbl[key] or STRINGS["pt-BR"][key] or key
end

return M
