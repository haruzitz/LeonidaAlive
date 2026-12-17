--!strict
-- Leonida Alive v1.1.0 In-Game Interactive HUD & Quick Text Chat
-- Toggled via Numpad 3 (HUD) and Numpad / (Quick Text Chat). Strictly < 256 KB.

local I18N = require("la_i18n")
local State = require("la_state")

State.bind_events(nil)

local function next_voice_for_npc(voices: { any }, current_id: string, gender: string): string?
    if #voices == 0 then
        return nil
    end
    local pool: { string } = {}
    for _, v in ipairs(voices) do
        if type(v) == "table" and type(v.id) == "string" then
            local vg = string.lower(tostring(v.gender or "any"))
            local ng = string.lower(gender)
            if vg == "any" or ng == "" or ng == "unknown" or vg == ng then
                table.insert(pool, v.id)
            end
        end
    end
    if #pool == 0 then
        for _, v in ipairs(voices) do
            if type(v) == "table" and type(v.id) == "string" then
                table.insert(pool, v.id)
            end
        end
    end
    if #pool == 0 then
        return nil
    end
    for idx, id in ipairs(pool) do
        if id == current_id then
            return pool[(idx % #pool) + 1]
        end
    end
    return pool[1]
end

local function draw_quick_text_window()
    local st = State.get()
    local target_label = if st.text_chat_target_name ~= "" then st.text_chat_target_name else "Cidadão Próximo"
    vise.ui.text("Alvo: " .. target_label .. "  (Digite no teclado e pressione ENTER para enviar, ESC para fechar)")
    vise.ui.separator()
    vise.ui.text("Atalhos Rápidos de Roleplay:")
    if vise.ui.button("Saudar: 'E aí, beleza?'") then
        State.send_cmd("text_chat", { text = "E aí, beleza? Como tá o movimento aqui?", npc_id = st.text_chat_target_id })
        st.text_chat_open = false
    end
    vise.ui.same_line()
    if vise.ui.button("Fofoca: 'O que rolou por aqui?'") then
        State.send_cmd("text_chat", { text = "Soube de alguma fofoca ou confusão aqui pelo bairro hoje?", npc_id = st.text_chat_target_id })
        st.text_chat_open = false
    end
    if vise.ui.button("Seguir: 'Vem comigo agora!'") then
        State.send_cmd("text_chat", { text = "[ACAO:seguir] Vem comigo agora, preciso da sua ajuda!", npc_id = st.text_chat_target_id })
        st.text_chat_open = false
    end
    vise.ui.same_line()
    if vise.ui.button("Carro: 'Entra no carro!'") then
        State.send_cmd("text_chat", { text = "Entra aí no carro comigo, bora dar uma volta!", npc_id = st.text_chat_target_id })
        st.text_chat_open = false
    end
end

local function draw_panel_contents()
    local st = State.get()
    local lang = st.lang

    vise.ui.text(I18N.t(lang, "dashboard_hint"))
    vise.ui.text(I18N.t(lang, "shortcuts_hint"))
    vise.ui.separator()

    if vise.ui.button(I18N.t(lang, "tab_settings")) then st.active_tab = 1 end
    vise.ui.same_line()
    if vise.ui.button(I18N.t(lang, "tab_voices")) then st.active_tab = 2 end
    vise.ui.same_line()
    if vise.ui.button(I18N.t(lang, "tab_citizens")) then st.active_tab = 3 end
    vise.ui.same_line()
    if vise.ui.button(I18N.t(lang, "tab_world")) then st.active_tab = 4 end
    vise.ui.separator()

    if st.active_tab == 1 then
        local next_density, changed = vise.ui.slider_int(I18N.t(lang, "density"), st.density, 0, 100)
        if changed then
            st.density = next_density
            State.send_cmd("set_density", { density = next_density })
        end

        local next_amb, amb_changed = vise.ui.checkbox(I18N.t(lang, "ambient_voice"), st.ambient_voice)
        if amb_changed then
            st.ambient_voice = next_amb
            State.send_cmd("toggle_ambient_voice", { enabled = next_amb })
        end

        if vise.ui.button(I18N.t(lang, "test_mic")) then
            State.send_cmd("test_mic", nil)
        end
        vise.ui.same_line()
        if vise.ui.button(I18N.t(lang, "refresh_apis")) then
            State.send_cmd("refresh_health", nil)
        end
        vise.ui.same_line()
        if vise.ui.button("PT-BR / EN-US") then
            st.lang = if st.lang == "pt-BR" then "en-US" else "pt-BR"
        end

        vise.ui.separator()
        if #st.keys == 0 then
            vise.ui.text(I18N.t(lang, "no_keys"))
        else
            for _, k in ipairs(st.keys) do
                if type(k) == "table" then
                    local cd = tonumber(k.cooldown_left_s or 0) or 0
                    local st_str = tostring(k.status or "HEALTHY")
                    if cd > 0 then
                        st_str = string.format("%s (%ds)", st_str, cd)
                    end
                    local ok_c = tonumber(k.success_count or 0) or 0
                    local err_c = tonumber(k.error_count or 0) or 0
                    vise.ui.text(string.format("[%s] %s (%s) — %s | %dms | OK:%d Err:%d",
                        tostring(k.provider_id or "?"),
                        tostring(k.label or ""),
                        tostring(k.masked_key or ""),
                        st_str,
                        tonumber(k.last_latency_ms or 0) or 0,
                        ok_c,
                        err_c
                    ))
                    if type(k.last_error) == "string" and k.last_error ~= "" then
                        vise.ui.text("   Ultimo erro: " .. k.last_error)
                    end
                end
            end
        end
    elseif st.active_tab == 2 then
        vise.ui.text(I18N.t(lang, "zero_sapi_note"))
        vise.ui.separator()
        if #st.voices == 0 then
            vise.ui.text("Sincronizando catálogo de vozes com o daemon...")
            if vise.ui.button(I18N.t(lang, "refresh_apis")) then
                State.send_cmd("refresh_health", nil)
            end
        else
            for i = 1, math.min(12, #st.voices) do
                local v = st.voices[i]
                if type(v) == "table" then
                    vise.ui.text(string.format("• %s [%s | %s | %s]",
                        tostring(v.display_name or v.id or "Voz"),
                        tostring(v.provider or ""),
                        tostring(v.gender or ""),
                        tostring(v.provider_voice_id or "")
                    ))
                end
            end
        end
    elseif st.active_tab == 3 then
        if #st.npcs == 0 then
            vise.ui.text(I18N.t(lang, "no_npcs"))
        else
            for i = 1, math.min(7, #st.npcs) do
                local n = st.npcs[i]
                if type(n) == "table" then
                    local npc_id = tostring(n.id or "")
                    local cur_voice = tostring(n.voice_profile_id or "auto")
                    vise.ui.text(string.format("%s (%s) — %s | Humor: %s | Voz: %s",
                        tostring(n.name or "NPC"),
                        tostring(n.status_label or "Desconhecido"),
                        tostring(n.last_zone or "Leonida"),
                        tostring(n.current_mood or "neutro"),
                        cur_voice
                    ))
                    vise.ui.text(string.format("  Amizade: %.0f | Confiança: %.0f | Medo: %.0f | Romance: %.0f",
                        tonumber(n.friendship or 0) or 0,
                        tonumber(n.trust or 0) or 0,
                        tonumber(n.fear or 0) or 0,
                        tonumber(n.romance or 0) or 0
                    ))
                    if type(n.current_thought) == "string" and n.current_thought ~= "" then
                        vise.ui.text("  Pensamento: \"" .. n.current_thought .. "\"")
                    end
                    if vise.ui.button(I18N.t(lang, "cycle_voice_btn") .. " #" .. tostring(i)) then
                        local nxt = next_voice_for_npc(st.voices, cur_voice, tostring(n.gender or ""))
                        if nxt ~= nil and npc_id ~= "" then
                            n.voice_profile_id = nxt
                            State.send_cmd("set_npc_voice", { npc_id = npc_id, voice_profile_id = nxt })
                        end
                    end
                    vise.ui.same_line()
                    if vise.ui.button(I18N.t(lang, "add_mem_btn") .. " #" .. tostring(i)) then
                        State.send_cmd("add_memory", {
                            npc_id = npc_id,
                            content = "Jogador conversou pessoalmente em " .. tostring(n.last_zone or "Leonida"),
                            importance = 6,
                        })
                    end
                end
            end
        end
    else
        if vise.ui.button(I18N.t(lang, "open_chat_btn")) then
            State.send_cmd("open_text_chat", nil)
        end
        vise.ui.same_line()
        if vise.ui.button(I18N.t(lang, "quick_hi")) then
            State.send_cmd("text_chat", { text = "E aí, tudo tranquilo por aqui?" })
        end
        vise.ui.same_line()
        if vise.ui.button(I18N.t(lang, "sim_event")) then
            State.send_cmd("trigger_event", {
                event_type = "shootout",
                zone = "Ocean Beach",
                summary = "Movimentação intensa reportada nas ruas de Ocean Beach!",
                severity = 4,
            })
        end
        vise.ui.separator()
        vise.ui.text("LeonidaGram (" .. tostring(#st.posts) .. " posts) | Leonida News (" .. tostring(#st.news) .. " notícias) | Fofocas (" .. tostring(#st.gossip) .. ")")
        for i = 1, math.min(4, #st.posts) do
            local p = st.posts[i]
            if type(p) == "table" then
                vise.ui.text(string.format("%s (%s): %s", tostring(p.author_name or ""), tostring(p.handle or ""), tostring(p.body or "")))
                if vise.ui.button(I18N.t(lang, "like") .. " #" .. tostring(p.id or i)) then
                    State.send_cmd("like_post", { post_id = p.id })
                end
            end
        end
    end
end

vise.ui.on_menu(function()
    local st = State.get()
    vise.ui.window(I18N.t(st.lang, "title"), draw_panel_contents, { width = 660, height = 460 })
end)

vise.ui.on_hud(function()
    local st = State.get()
    if st.text_chat_open then
        vise.ui.window("Chat por Texto Rápido [Numpad /]", draw_quick_text_window, { width = 560, height = 165 })
    end
    if st.hud_open then
        vise.ui.window(I18N.t(st.lang, "title") .. " [Numpad 3]", draw_panel_contents, { width = 660, height = 460 })
    end
end)

vise.on_unload(function(_reason)
    State.unbind_events()
end)

vise.log("[LeonidaAlive v1.1.0] HUD Luau carregada (PTT: Numpad 2 | HUD: Numpad 3 | Texto: Numpad / | Cancelar: Numpad *).")
