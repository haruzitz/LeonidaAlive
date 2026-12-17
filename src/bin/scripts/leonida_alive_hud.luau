--!strict
-- Leonida Alive In-Game Interactive HUD (4 Tabs via vise.ui, toggled by Numpad * or VISE Menu)
-- Strictly < 256 KB. Keys strictly outside F1-F12.

local I18N = require("la_i18n")
local State = require("la_state")

State.bind_events(nil)

local function draw_panel_contents()
    local st = State.get()
    local lang = st.lang

    vise.ui.text(I18N.t(lang, "dashboard_hint"))
    vise.ui.text("Atalhos: Numpad 0 (PTT) | Numpad * (HUD) | Numpad - (Texto) | Numpad 7 (Cancelar)")
    vise.ui.separator()

    -- Tab bar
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
        if vise.ui.button("PT-BR / EN-US") then
            st.lang = if st.lang == "pt-BR" then "en-US" else "pt-BR"
        end
        vise.ui.same_line()
        if vise.ui.button("Atualizar Saúde das APIs") then
            State.send_cmd("refresh_health", nil)
        end
        vise.ui.separator()
        if #st.keys == 0 then
            vise.ui.text(I18N.t(lang, "no_keys"))
        else
            for _, k in ipairs(st.keys) do
                if type(k) == "table" then
                    vise.ui.text(string.format("[%s] %s (%s) — %s | %dms",
                        tostring(k.provider_id or "?"),
                        tostring(k.label or ""),
                        tostring(k.masked_key or ""),
                        tostring(k.status or "HEALTHY"),
                        tonumber(k.last_latency_ms or 0) or 0
                    ))
                end
            end
        end
    elseif st.active_tab == 2 then
        vise.ui.text(I18N.t(lang, "zero_sapi_note"))
        vise.ui.text("Para ouvir prévias e importar pastas .wav de clonagem, abra http://127.0.0.1:8787 (aba Vozes).")
    elseif st.active_tab == 3 then
        if #st.npcs == 0 then
            vise.ui.text(I18N.t(lang, "no_npcs"))
        else
            for i = 1, math.min(8, #st.npcs) do
                local n = st.npcs[i]
                if type(n) == "table" then
                    vise.ui.text(string.format("%s (%s) — %s | Humor: %s",
                        tostring(n.name or "NPC"),
                        tostring(n.status_label or "Desconhecido"),
                        tostring(n.last_zone or "Leonida"),
                        tostring(n.current_mood or "neutro")
                    ))
                    if type(n.current_thought) == "string" and n.current_thought ~= "" then
                        vise.ui.text("  Pensamento: \"" .. n.current_thought .. "\"")
                    end
                    if vise.ui.button(I18N.t(lang, "add_mem_btn") .. " #" .. tostring(i)) then
                        State.send_cmd("add_memory", {
                            npc_id = tostring(n.id or ""),
                            content = "Jogador interagiu pessoalmente em " .. tostring(n.last_zone or "Leonida"),
                            importance = 6,
                        })
                    end
                end
            end
        end
    else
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
    vise.ui.window(I18N.t(st.lang, "title"), draw_panel_contents, { width = 620, height = 430 })
end)

vise.ui.on_hud(function()
    local st = State.get()
    if not st.hud_open then
        return
    end
    vise.ui.window(I18N.t(st.lang, "title") .. " [Numpad *]", draw_panel_contents, { width = 620, height = 430 })
end)

vise.on_unload(function(_reason)
    State.unbind_events()
end)

vise.log("[LeonidaAlive] HUD Luau carregada (Numpad * para abrir/fechar).")
