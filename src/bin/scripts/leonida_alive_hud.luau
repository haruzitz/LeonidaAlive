--!strict
-- Leonida Alive v1.2.0 In-Game Dark Menu & Quick Text Chat powered by VISE 0.7.1 `ui_kit.luau`.
-- Zero `vise.gameui.page` white screen, zero DX12 ImGui requirement (works 100% with enable_overlay=false).
-- Live PTT pill, VU meter, target preview, and subtitles are rendered by Win32GdiOverlay inside LeonidaAlive.asi.

local I18N = require("la_i18n")
local State = require("la_state")

State.bind_events(nil)

local ui_ok, ui_mod = pcall(require, "ui_kit")
local UI: any = if ui_ok and type(ui_mod) == "table" then ui_mod else nil

local ph_ok, ph_mod = pcall(require, "prompt_hub")
local PromptHub: any = if ph_ok and type(ph_mod) == "table" then ph_mod else nil

local main_page: any = nil
local chat_menu: any = nil
local seen_hud_seq = State.get().hud_toggle_seq
local seen_chat_seq = State.get().text_chat_seq
local ack_timer = 0.0
local prompt_focus_handle: any = nil

local function gender_pt(g: string): string
    local low = string.lower(g)
    if low == "female" or low == "f" then
        return "Mulher"
    end
    return "Homem"
end

local function next_voice_for_npc(voices: { any }, current_id: string, gender: string): (string?, string?)
    if #voices == 0 then
        return nil, nil
    end
    local pool: { any } = {}
    local ng = string.lower(gender)
    for _, v in ipairs(voices) do
        if type(v) == "table" and type(v.id) == "string" then
            local vg = string.lower(tostring(v.gender or "any"))
            if vg == "any" or ng == "" or ng == "unknown" or vg == ng then
                table.insert(pool, v)
            end
        end
    end
    if #pool == 0 then
        for _, v in ipairs(voices) do
            if type(v) == "table" and type(v.id) == "string" then
                table.insert(pool, v)
            end
        end
    end
    if #pool == 0 then
        return nil, nil
    end
    for idx, v in ipairs(pool) do
        if v.id == current_id then
            local nxt = pool[(idx % #pool) + 1]
            return tostring(nxt.id), tostring(nxt.display_name or nxt.id)
        end
    end
    return tostring(pool[1].id), tostring(pool[1].display_name or pool[1].id)
end

local function notify_dark(msg: string)
    if UI ~= nil and UI.notify ~= nil then
        pcall(UI.notify, msg)
    end
end

local function build_settings_rows(): { any }
    local st = State.get()
    local rows: { any } = {}

    table.insert(rows, UI.header("CONTROLES & SIMULACAO"))
    table.insert(rows, UI.toggle("Conversas 3D na Rua (NPC-NPC)", st.ambient_voice, function(on: boolean)
        st.ambient_voice = on
        State.send_cmd("toggle_ambient_voice", { enabled = on })
    end, {
        desc = "Ativa ou silencia vozes espaciais 3D entre moradores ao seu redor (canceladas na hora ao segurar Numpad 2).",
    }))

    table.insert(rows, UI.toggle("Visao Multimodal IA (Camera)", st.vision_enabled, function(on: boolean)
        st.vision_enabled = on
        State.send_cmd("toggle_vision", { enabled = on })
    end, {
        desc = "Captura 1 frame leve ao falar para o NPC ver roupas, carro e cena ao redor.",
    }))

    table.insert(rows, UI.slider("Densidade de Vida da Cidade", {
        min = 0,
        max = 100,
        step = 5,
        value = math.clamp(math.floor(st.density or 45), 0, 100),
        format = "%d%%",
        desc = "Controla a frequencia de conversas espontaneas e eventos sociais (90-180s de intervalo anti-rate-limit).",
    }, function(val: number)
        st.density = val
        State.send_cmd("set_density", { density = val })
    end))

    table.insert(rows, UI.action("Abrir Chat por Texto (Numpad /)", function()
        if UI ~= nil then
            UI.close_all()
        end
        State.send_cmd("open_text_chat", nil)
    end, {
        desc = "Envia uma mensagem digitada no teclado ou fala rapida direto para o NPC focado na sua frente.",
    }))

    table.insert(rows, UI.action("Testar Microfone (3s)", function()
        State.send_cmd("test_mic", nil)
        notify_dark("Testando microfone por 3 segundos...")
    end, {
        desc = "Verifica captura do microfone configurado para o Push-to-Talk (Numpad 2).",
    }))

    table.insert(rows, UI.action("Atualizar Saude das Chaves & Vozes", function()
        State.send_cmd("refresh_health", nil)
        notify_dark("Sincronizando chaves e catalogo de vozes com o daemon...")
    end, {
        desc = "Dashboard Web completo para gerenciar chaves API e clonar vozes: http://127.0.0.1:8787",
    }))

    table.insert(rows, UI.header("SAUDE DO POOL DE CHAVES API"))
    if #st.keys == 0 then
        table.insert(rows, UI.info("Nenhuma chave cadastrada", "http://127.0.0.1:8787", {
            desc = "Abra http://127.0.0.1:8787 no navegador para adicionar chaves Gemini, Groq, OpenRouter ou ElevenLabs.",
        }))
    else
        for _, k in ipairs(st.keys) do
            if type(k) == "table" then
                local prov = string.upper(tostring(k.provider_id or "API"))
                local status = tostring(k.status or "HEALTHY")
                local cd = tonumber(k.cooldown_left_s or 0) or 0
                if cd > 0 then
                    status = string.format("%s (%ds)", status, cd)
                end
                local lat = tonumber(k.last_latency_ms or 0) or 0
                local ok_c = tonumber(k.success_count or 0) or 0
                local err_c = tonumber(k.error_count or 0) or 0
                local detail_txt = string.format(
                    "Chave: %s (%s)\nStatus: %s | Ultima latencia: %d ms\nChamadas OK: %d | Erros: %d",
                    tostring(k.label or prov),
                    tostring(k.masked_key or "***"),
                    status,
                    lat,
                    ok_c,
                    err_c
                )
                if type(k.last_error) == "string" and k.last_error ~= "" then
                    detail_txt ..= "\nUltimo erro: " .. k.last_error
                end
                table.insert(rows, UI.info(prov .. " · " .. tostring(k.label or "Chave"), status, {
                    desc = detail_txt,
                }))
            end
        end
    end

    return rows
end

local function build_citizens_rows(): { any }
    local st = State.get()
    local rows: { any } = {}

    table.insert(rows, UI.header("CIDADAOS CONHECIDOS & VOZES"))
    if #st.npcs == 0 then
        table.insert(rows, UI.info("Nenhum cidadao salvo ainda", "Segure Numpad 2", {
            desc = "Aproxime-se de qualquer pessoa na sua frente e segure Numpad 2 (voz) ou Numpad / (texto).",
        }))
    else
        for i = 1, math.min(8, #st.npcs) do
            local n = st.npcs[i]
            if type(n) == "table" then
                local npc_id = tostring(n.id or "")
                local nm = tostring(n.name or "Cidadao")
                local gen = gender_pt(tostring(n.gender or "male"))
                local occ = tostring(n.occupation or "Morador")
                local mood = tostring(n.current_mood or "neutro")
                local zone = tostring(n.last_zone or "Leonida")
                local cur_v = tostring(n.voice_profile_id or "auto")
                local desc = string.format(
                    "%s · %s em %s\nHumor atual: %s | Voz: %s\nEnter: Trocar voz deste NPC (respeitando genero).",
                    gen,
                    occ,
                    zone,
                    mood,
                    cur_v
                )
                if type(n.current_thought) == "string" and n.current_thought ~= "" then
                    desc ..= "\nPensamento: \"" .. tostring(n.current_thought) .. "\""
                end
                table.insert(rows, UI.action(nm .. " (" .. gen .. ")", function()
                    local nxt_id, nxt_name = next_voice_for_npc(st.voices, cur_v, tostring(n.gender or "male"))
                    if nxt_id ~= nil and npc_id ~= "" then
                        n.voice_profile_id = nxt_id
                        State.send_cmd("set_npc_voice", { npc_id = npc_id, voice_profile_id = nxt_id })
                        notify_dark("Voz de " .. nm .. " alterada para " .. tostring(nxt_name))
                        if main_page ~= nil and main_page.tabs[2] and main_page.tabs[2].list then
                            main_page.tabs[2].list:set_rows(build_citizens_rows())
                        end
                    end
                end, {
                    badge = cur_v,
                    desc = desc,
                }))

                table.insert(rows, UI.action("   Chamar " .. nm .. " por SMS (Aliado)", function()
                    if npc_id ~= "" then
                        State.send_cmd("send_sms", { npc_id = npc_id, body = "Vem comigo agora, preciso de ajuda!" })
                        notify_dark("SMS enviado para " .. nm)
                    end
                end, {
                    desc = "Envia SMS pedindo para " .. nm .. " seguir/ajudar voce.",
                }))
            end
        end
    end

    table.insert(rows, UI.header("VOZES NEURAIS ATIVAS"))
    for i = 1, math.min(10, #st.voices) do
        local v = st.voices[i]
        if type(v) == "table" then
            table.insert(rows, UI.info(
                tostring(v.display_name or v.id or "Voz"),
                string.upper(tostring(v.provider or "")),
                { desc = "Genero: " .. gender_pt(tostring(v.gender or "male")) .. " | ID: " .. tostring(v.id or "") }
            ))
        end
    end

    return rows
end

local function build_social_rows(): { any }
    local st = State.get()
    local rows: { any } = {}

    table.insert(rows, UI.header("LEONIDAGRAM — FEED DA CIDADE"))
    if #st.posts == 0 then
        table.insert(rows, UI.info("Feed tranquilo agora", "Explore Vice City", {
            desc = "Os moradores publicam no LeonidaGram quando presenciam tiroteios, perseguicoes ou conversas marcantes.",
        }))
    else
        for i = 1, math.min(6, #st.posts) do
            local p = st.posts[i]
            if type(p) == "table" then
                local pid = p.id
                local author = tostring(p.author_name or "Morador")
                local handle = tostring(p.handle or "@leonida")
                local body = tostring(p.body or "")
                local likes = tonumber(p.likes or 0) or 0
                local zone = tostring(p.zone or "Vice City")
                table.insert(rows, UI.action(author .. " (" .. handle .. ")", function()
                    if pid ~= nil then
                        p.likes = likes + 1
                        State.send_cmd("like_post", { post_id = pid })
                        notify_dark("Voce curtiu o post de " .. author)
                        if main_page ~= nil and main_page.tabs[3] and main_page.tabs[3].list then
                            main_page.tabs[3].list:set_rows(build_social_rows())
                        end
                    end
                end, {
                    badge = tostring(likes) .. " likes",
                    desc = string.format("[%s]\n%s\n\nPressione Enter para curtir este post.", zone, body),
                }))
            end
        end
    end

    return rows
end

local function build_news_rows(): { any }
    local st = State.get()
    local rows: { any } = {}

    table.insert(rows, UI.header("LEONIDA NEWS — PLANTAO"))
    if #st.news == 0 then
        table.insert(rows, UI.info("Sem manchetes urgentes", "Cidade estavel", {
            desc = "Boletins dinamicos aparecem aqui quando eventos graves acontecem em Leonida.",
        }))
    else
        for i = 1, math.min(5, #st.news) do
            local n = st.news[i]
            if type(n) == "table" then
                local zone = tostring(n.zone or "Leonida")
                local head = tostring(n.headline or "Plantao Leonida News")
                local lead = tostring(n.lead or n.body or "")
                table.insert(rows, UI.info(head, zone, {
                    desc = string.format("[%s · Severidade %s]\n%s", zone, tostring(n.severity or 1), lead),
                }))
            end
        end
    end

    table.insert(rows, UI.header("GRAFO DE FOFOCAS & RUMORES"))
    if #st.gossip == 0 then
        table.insert(rows, UI.info("Nenhum rumor circulando", "0 fofocas", {
            desc = "Testemunhas espalham rumores para contatos proximos quando veem crimes, brigas ou romances.",
        }))
    else
        for i = 1, math.min(5, #st.gossip) do
            local g = st.gossip[i]
            if type(g) == "table" then
                local topic = string.upper(tostring(g.topic or "RUMOR"))
                local summary = tostring(g.summary or "")
                local hops = tonumber(g.hop_count or 1) or 1
                table.insert(rows, UI.info(topic, tostring(hops) .. " salto(s)", {
                    desc = summary,
                }))
            end
        end
    end

    table.insert(rows, UI.header("SIMULADOR DE TESTE"))
    table.insert(rows, UI.action("Disparar Evento de Teste em Ocean Beach", function()
        State.send_cmd("trigger_event", {
            event_type = "shootout",
            zone = "Ocean Beach",
            summary = "Movimentacao intensa reportada nas ruas de Ocean Beach!",
            severity = 4,
        })
        notify_dark("Evento enviado ao motor social de Leonida!")
    end, {
        desc = "Gera uma fofoca, post no LeonidaGram e manchete no Leonida News para testar o mundo vivo.",
    }))

    return rows
end

local function refresh_main_page()
    if UI == nil or main_page == nil then
        return
    end
    if main_page.tabs[1] and main_page.tabs[1].list then
        main_page.tabs[1].list:set_rows(build_settings_rows())
    end
    if main_page.tabs[2] and main_page.tabs[2].list then
        main_page.tabs[2].list:set_rows(build_citizens_rows())
    end
    if main_page.tabs[3] and main_page.tabs[3].list then
        main_page.tabs[3].list:set_rows(build_social_rows())
    end
    if main_page.tabs[4] and main_page.tabs[4].list then
        main_page.tabs[4].list:set_rows(build_news_rows())
    end
end

local function send_quick_line(text: string)
    local st = State.get()
    if UI ~= nil then
        UI.close_all()
    end
    State.send_cmd("text_chat", {
        text = text,
        npc_id = st.text_chat_target_id,
    })
end

local function open_quick_chat_menu()
    if UI == nil then
        return
    end
    local st = State.get()
    local who = if st.text_chat_target_name ~= "" then st.text_chat_target_name else "Cidadao Proximo"
    local gen = gender_pt(st.text_chat_target_gender)
    local role = if st.text_chat_target_role ~= "" then st.text_chat_target_role else "Morador"
    local title = string.format("%s (%s)", who, gen)

    local rows: { any } = {
        UI.header(string.upper(role) .. " · CHAT POR TEXTO"),
        UI.action("Digitar mensagem livre no teclado...", function()
            UI.close_all()
            local kb = UI.keyboard({
                title = "Falar com " .. who .. " (" .. gen .. ")",
                value = "",
                max = 140,
                on_done = function(typed: string)
                    local clean = string.gsub(typed or "", "^%s*(.-)%s*$", "%1")
                    if clean ~= "" then
                        State.send_cmd("text_chat", {
                            text = clean,
                            npc_id = st.text_chat_target_id,
                        })
                    end
                end,
            })
            if kb ~= nil and kb.open ~= nil then
                kb:open()
            end
        end),
        UI.header("FALAS RAPIDAS DE ROLEPLAY"),
        UI.action("Saudar: 'E ai, beleza? Como ta o movimento?'", function()
            send_quick_line("E ai, beleza? Como ta o movimento por aqui hoje?")
        end),
        UI.action("Fofoca: 'Soube de alguma novidade aqui no bairro?'", function()
            send_quick_line("Soube de alguma fofoca ou confusao aqui pelo bairro hoje?")
        end),
        UI.action("Aliado: 'Vem comigo agora, preciso de ajuda!'", function()
            send_quick_line("[ACAO:seguir] Vem comigo agora, preciso da sua ajuda!")
        end),
        UI.action("Carona: 'Entra ai no carro comigo!'", function()
            send_quick_line("[ACAO:entrar_carro] Entra ai no carro comigo, bora dar uma volta!")
        end),
        UI.action("Intimidar: 'Sai correndo daqui agora!'", function()
            send_quick_line("[ACAO:fugir] Sai correndo daqui agora antes que sobre pra voce!")
        end),
        UI.action("Dispensar / Parar acao atual", function()
            if UI ~= nil then
                UI.close_all()
            end
            State.send_cmd("cancel", nil)
        end),
    }

    chat_menu = UI.menu(title, rows, {
        footer = "Enter seleciona · Setas navegam · Backspace/Esc fecha",
    })
    UI.focus(chat_menu)
end

if UI ~= nil then
    local ok, err = pcall(function()
        UI.set_density("auto")
        main_page = UI.page({
            title = I18N.t(State.get().lang, "title") .. " v1.3.0",
            tabs = {
                { name = "Config & IA", rows = build_settings_rows() },
                { name = "Cidadaos & Vozes", rows = build_citizens_rows() },
                { name = "LeonidaGram", rows = build_social_rows() },
                { name = "Noticias & Fofocas", rows = build_news_rows() },
            },
            on_open = function()
                State.send_cmd("refresh_health", nil)
                refresh_main_page()
            end,
        })
        UI.register("Leonida Alive", main_page, {
            desc = "Mundo Vivo & NPCs com IA (Numpad 2 PTT, Numpad 3 Menu, Numpad / Chat)",
        })
    end)
    if not ok then
        vise.log("[LeonidaAlive] Falha ao iniciar ui_kit: " .. tostring(err))
        main_page = nil
    end
    if PromptHub ~= nil then
        pcall(function()
            prompt_focus_handle = PromptHub.register({
                id = "la_focus_talk",
                group = "ped_social",
                priority = 40,
                text = "Chat IA / Voz (Numpad 2)",
                range = 9.0,
                when = function()
                    local st = State.get()
                    return type(st.lock_target) == "table" and st.lock_target.active == true
                end,
                on_press = function()
                    State.send_cmd("open_text_chat", nil)
                end,
            })
        end)
    end
end

vise.on_tick(function(dt: number)
    local st = State.get()

    ack_timer -= dt
    if ack_timer <= 0.0 then
        ack_timer = 2.0
        State.send_cmd("luau_ack", nil)
    end

    if PromptHub ~= nil then
        if type(st.lock_target) == "table" and st.lock_target.active == true and prompt_focus_handle ~= nil then
            local nm = tostring(st.lock_target.target_name or "NPC")
            pcall(function()
                prompt_focus_handle:set_text("Falar com " .. nm .. " (Numpad 2 / Chat)")
            end)
        end
        pcall(PromptHub.tick, dt)
    end

    if UI ~= nil then
        if st.hud_toggle_seq ~= seen_hud_seq then
            seen_hud_seq = st.hud_toggle_seq
            if main_page ~= nil then
                if chat_menu ~= nil and UI.is_open(chat_menu) then
                    UI.close_all()
                end
                refresh_main_page()
                UI.toggle_open(main_page)
            end
        end

        if st.open_tab_req > 0 then
            local tab_idx = st.open_tab_req
            st.open_tab_req = 0
            if main_page ~= nil then
                refresh_main_page()
                main_page:set_tab(tab_idx)
                if not UI.is_open(main_page) then
                    main_page:open()
                end
            end
        end

        if st.text_chat_seq ~= seen_chat_seq then
            seen_chat_seq = st.text_chat_seq
            if chat_menu ~= nil and UI.is_open(chat_menu) then
                UI.close_all()
            else
                if main_page ~= nil and UI.is_open(main_page) then
                    UI.close_all()
                end
                open_quick_chat_menu()
            end
        end

        pcall(UI.tick, dt)
    end
end)

vise.on_unload(function(_reason)
    if PromptHub ~= nil and prompt_focus_handle ~= nil then
        pcall(function()
            prompt_focus_handle:remove()
        end)
    end
    if UI ~= nil then
        pcall(UI.close_all)
    end
    State.unbind_events()
end)

vise.log("[LeonidaAlive v1.3.0] Menu escuro ui_kit + PromptHub carregados (PTT: Numpad 2 | Menu: Numpad 3 | Chat: Numpad / | Cancelar: Numpad *).")
