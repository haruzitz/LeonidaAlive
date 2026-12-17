--!strict
-- Leonida Alive Native Phone Integration via vise.gameui.phone (compatible with vise-apps).
-- Registers LeonidaGram, Leonida News, and AI Contacts without hardcoding icon slots.
-- Strictly < 256 KB.

local I18N = require("la_i18n")
local State = require("la_state")

local social_app_id: number? = nil
local news_app_id: number? = nil
local contacts_app_id: number? = nil
local active_page: string? = nil
local active_page_kind: string = ""
local retry_timer = 0.0
local registered_contacts: { [string]: number } = {}

local function open_social_page()
    local st = State.get()
    local lines: { string } = {}
    for i = 1, math.min(5, #st.posts) do
        local p = st.posts[i]
        if type(p) == "table" then
            table.insert(lines, string.format("%s (%s): %s [%d curtidas]",
                tostring(p.author_name or "Morador"),
                tostring(p.handle or "@leonida"),
                tostring(p.body or ""),
                tonumber(p.likes or 0) or 0
            ))
        end
    end
    if #lines == 0 then
        table.insert(lines, "Nenhum post no feed ainda. Explore Vice City!")
    end
    local h, _ = vise.gameui.page(I18N.t(st.lang, "app_social"), table.concat(lines, "\n\n"), { I18N.t(st.lang, "like"), I18N.t(st.lang, "close") })
    if type(h) == "string" then
        active_page = h
        active_page_kind = "social"
    end
end

local function open_news_page()
    local st = State.get()
    local lines: { string } = {}
    for i = 1, math.min(4, #st.news) do
        local n = st.news[i]
        if type(n) == "table" then
            table.insert(lines, string.format("[%s] %s\n%s",
                tostring(n.zone or "Leonida"),
                tostring(n.headline or ""),
                tostring(n.body or "")
            ))
        end
    end
    if #lines == 0 then
        table.insert(lines, "Tudo calmo em Leonida por enquanto.")
    end
    local h, _ = vise.gameui.page(I18N.t(st.lang, "app_news"), table.concat(lines, "\n\n"), { I18N.t(st.lang, "close") })
    if type(h) == "string" then
        active_page = h
        active_page_kind = "news"
    end
end

local function open_contacts_page()
    local st = State.get()
    local lines: { string } = {}
    for i = 1, math.min(5, #st.npcs) do
        local n = st.npcs[i]
        if type(n) == "table" then
            table.insert(lines, string.format("%s — %s (%s)",
                tostring(n.name or "NPC"),
                tostring(n.status_label or "Conhecido"),
                tostring(n.last_zone or "Leonida")
            ))
        end
    end
    if #lines == 0 then
        table.insert(lines, "Fale com cidadãos usando Numpad 0 para adicioná-los aqui.")
    end
    local h, _ = vise.gameui.page(I18N.t(st.lang, "app_contacts"), table.concat(lines, "\n"), { I18N.t(st.lang, "call_ally"), I18N.t(st.lang, "close") })
    if type(h) == "string" then
        active_page = h
        active_page_kind = "contacts"
    end
end

State.bind_events(function(kind: string, data: any)
    if not vise.gameui.available() then return end
    local st = State.get()
    if kind == "social_post" and type(data) == "table" then
        vise.gameui.phone.feed_post(tostring(data.author_name or "LeonidaGram"), tostring(data.body or ""))
    elseif kind == "breaking_news" and type(data) == "table" then
        vise.gameui.notice("banner", I18N.t(st.lang, "breaking"), tostring(data.headline or ""), nil, 6.0)
    elseif kind == "sms" and type(data) == "table" then
        local who = tostring(data.npc_name or "Contato")
        vise.gameui.phone.message_send(who, tostring(data.body or ""))
        vise.gameui.notice("toast", I18N.t(st.lang, "new_sms") .. " " .. who, tostring(data.body or ""), nil, 4.5)
    end
end)

vise.on_tick(function(dt: number)
    if not vise.gameui.available() then
        return
    end

    -- Lazily register phone apps without hardcoding icon slots (coexists with vise-apps)
    retry_timer -= dt
    if retry_timer <= 0.0 then
        retry_timer = 10.0
        local st = State.get()
        if social_app_id == nil then
            local id, _ = vise.gameui.phone.app_add("la_leonidagram", I18N.t(st.lang, "app_social"))
            if type(id) == "number" then social_app_id = id end
        end
        if news_app_id == nil then
            local id, _ = vise.gameui.phone.app_add("la_news", I18N.t(st.lang, "app_news"))
            if type(id) == "number" then news_app_id = id end
        end
        if contacts_app_id == nil then
            local id, _ = vise.gameui.phone.app_add("la_contacts", I18N.t(st.lang, "app_contacts"))
            if type(id) == "number" then contacts_app_id = id end
        end
        -- Sync known NPCs to native phone contacts
        for i = 1, math.min(6, #st.npcs) do
            local n = st.npcs[i]
            if type(n) == "table" and type(n.id) == "string" and registered_contacts[n.id] == nil then
                local cid, _ = vise.gameui.phone_contact_add(tostring(n.name or "Cidadão"), tostring(n.occupation or "Leonida"))
                if type(cid) == "number" then
                    registered_contacts[n.id] = cid
                end
            end
        end
    end

    -- Poll registered phone apps
    if social_app_id ~= nil then
        local pressed, _ = vise.gameui.phone.app_poll(social_app_id)
        if type(pressed) == "number" and pressed > 0 then
            open_social_page()
        end
    end
    if news_app_id ~= nil then
        local pressed, _ = vise.gameui.phone.app_poll(news_app_id)
        if type(pressed) == "number" and pressed > 0 then
            open_news_page()
        end
    end
    if contacts_app_id ~= nil then
        local pressed, _ = vise.gameui.phone.app_poll(contacts_app_id)
        if type(pressed) == "number" and pressed > 0 then
            open_contacts_page()
        end
    end

    -- Poll native phone contacts for quick meetup SMS
    local st = State.get()
    for npc_id, cid in pairs(registered_contacts) do
        local sel, _ = vise.gameui.phone_contact_poll(cid)
        if type(sel) == "number" and sel > 0 then
            State.send_cmd("send_sms", { npc_id = npc_id, body = "Vem comigo agora, tô precisando de reforço!" })
        end
    end

    -- Poll active modal page actions
    if active_page ~= nil then
        local btn, _ = vise.gameui.page_poll(active_page)
        if type(btn) == "number" and btn > 0 then
            if active_page_kind == "social" and btn == 1 and #st.posts > 0 then
                local p = st.posts[1]
                if type(p) == "table" and p.id ~= nil then
                    State.send_cmd("like_post", { post_id = p.id })
                end
            elseif active_page_kind == "contacts" and btn == 1 and #st.npcs > 0 then
                local n = st.npcs[1]
                if type(n) == "table" and type(n.id) == "string" then
                    State.send_cmd("send_sms", { npc_id = n.id, body = "Vem comigo agora!" })
                end
            end
            vise.gameui.page_close(active_page)
            active_page = nil
        end
    end
end)

vise.on_unload(function(_reason)
    if social_app_id ~= nil then vise.gameui.phone.app_remove(social_app_id) end
    if news_app_id ~= nil then vise.gameui.phone.app_remove(news_app_id) end
    if contacts_app_id ~= nil then vise.gameui.phone.app_remove(contacts_app_id) end
    for _, cid in pairs(registered_contacts) do
        vise.gameui.phone_contact_remove(cid)
    end
    State.unbind_events()
end)

vise.log("[LeonidaAlive] Integração nativa de celular (vise.gameui.phone) carregada.")
