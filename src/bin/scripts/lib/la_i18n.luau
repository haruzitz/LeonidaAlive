--!strict
-- Leonida Alive i18n module (PT-BR first-class + EN-US)

local M = {}

local STRINGS: { [string]: { [string]: string } } = {
    ["pt-BR"] = {
        title = "Leonida Alive — Mundo Vivo & IA",
        tab_settings = "1. Configs & Saúde APIs",
        tab_voices = "2. Vozes",
        tab_citizens = "3. Cidadãos & Memórias",
        tab_world = "4. Mundo Vivo & Roleplay",
        density = "Densidade de Vida da Cidade (%)",
        dashboard_hint = "Dashboard Completo / Pool de Chaves: http://127.0.0.1:8787",
        zero_sapi_note = "Zero vozes SAPI do Windows: apenas Gemini, ElevenLabs, Inworld, Kokoro, Chatterbox, Qwen3, Piper & Edge Neural.",
        no_keys = "Nenhuma chave sincronizada ainda. Adicione chaves no Dashboard :8787.",
        no_npcs = "Nenhum cidadão registrado ainda. Fale com alguém usando Numpad 0.",
        sim_event = "Simular Evento de Rua (Teste)",
        add_mem_btn = "Registrar Memória de Encontro",
        quick_hi = "Falar rápido: 'E aí, tudo tranquilo por aqui?'",
        quick_follow = "Pedir aliado: 'Vem comigo agora!'",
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
        title = "Leonida Alive — Living World & AI",
        tab_settings = "1. Settings & API Health",
        tab_voices = "2. Voices",
        tab_citizens = "3. Citizens & Memories",
        tab_world = "4. Living World & RP",
        density = "City Life Density (%)",
        dashboard_hint = "Full Dashboard / Key Pool: http://127.0.0.1:8787",
        zero_sapi_note = "Zero Windows SAPI voices: Gemini, ElevenLabs, Inworld, Kokoro, Chatterbox, Qwen3, Piper & Edge Neural only.",
        no_keys = "No keys synced yet. Add keys in Dashboard :8787.",
        no_npcs = "No citizens tracked yet. Hold Numpad 0 near an NPC.",
        sim_event = "Trigger Test Street Event",
        add_mem_btn = "Add Encounter Memory",
        quick_hi = "Quick say: 'Hey, how is it going around here?'",
        quick_follow = "Call ally: 'Come with me now!'",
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
