--!strict
-- Leonida Alive v1.2.0 Native Phone Integration via vise.gameui.phone (compatible with vise-apps).
-- Loads real 128x128 RGBA PNG app icons via picture_load (OberDriver pattern) and opens dark ui_kit tabs
-- (zero white `vise.gameui.page` boxes!). Strictly < 256 KB.

local I18N = require("la_i18n")
local State = require("la_state")

local ICON_SOCIAL_PATH = "media/la_social.png"
local ICON_NEWS_PATH = "media/la_news.png"
local ICON_CONTACTS_PATH = "media/la_contacts.png"

local social_icon_key: (string | number)? = nil
local news_icon_key: (string | number)? = nil
local contacts_icon_key: (string | number)? = nil

local social_app_id: number? = nil
local news_app_id: number? = nil
local contacts_app_id: number? = nil
local retry_timer = 0.0
local registered_contacts: { [string]: number } = {}

local function ensure_icon(current: (string | number)?, rel_path: string, tex_name: string): (string | number)?
    if current ~= nil then
        return current
    end
    local ok, key, _err = pcall(vise.gameui.picture_load, rel_path, tex_name)
    if ok and (type(key) == "string" or type(key) == "number") and key ~= 0 and key ~= "" then
        return key
    end
    return nil
end

local function open_dark_tab(tab_index: number)
    vise.events.emit("leonida_alive:open_tab", { tab = tab_index })
end

State.bind_events(function(kind: string, data: any)
    if not vise.gameui.available() then return end
    local st = State.get()
    if kind == "social_post" and type(data) == "table" then
        pcall(vise.gameui.phone.feed_post, tostring(data.author_name or "LeonidaGram"), tostring(data.body or ""), social_icon_key)
    elseif kind == "breaking_news" and type(data) == "table" then
        pcall(vise.gameui.notice, "banner", I18N.t(st.lang, "breaking"), tostring(data.headline or ""), news_icon_key, 5.5)
    elseif kind == "sms" and type(data) == "table" then
        local who = tostring(data.npc_name or "Contato")
        pcall(vise.gameui.phone.message_send, who, tostring(data.body or ""))
        pcall(vise.gameui.notice, "toast", I18N.t(st.lang, "new_sms") .. " " .. who, tostring(data.body or ""), contacts_icon_key, 4.5)
    end
end)

vise.on_tick(function(dt: number)
    if not vise.gameui.available() then
        return
    end

    retry_timer -= dt
    if retry_timer <= 0.0 then
        retry_timer = 8.0
        local st = State.get()

        social_icon_key = ensure_icon(social_icon_key, ICON_SOCIAL_PATH, "la_social")
        news_icon_key = ensure_icon(news_icon_key, ICON_NEWS_PATH, "la_news")
        contacts_icon_key = ensure_icon(contacts_icon_key, ICON_CONTACTS_PATH, "la_contacts")

        if social_app_id == nil then
            local ok, id = pcall(vise.gameui.phone.app_add, "la_leonidagram", I18N.t(st.lang, "app_social"), social_icon_key)
            if ok and type(id) == "number" and id ~= 0 then social_app_id = id end
        end
        if news_app_id == nil then
            local ok, id = pcall(vise.gameui.phone.app_add, "la_news", I18N.t(st.lang, "app_news"), news_icon_key)
            if ok and type(id) == "number" and id ~= 0 then news_app_id = id end
        end
        if contacts_app_id == nil then
            local ok, id = pcall(vise.gameui.phone.app_add, "la_contacts", I18N.t(st.lang, "app_contacts"), contacts_icon_key)
            if ok and type(id) == "number" and id ~= 0 then contacts_app_id = id end
        end

        for i = 1, math.min(6, #st.npcs) do
            local n = st.npcs[i]
            if type(n) == "table" and type(n.id) == "string" and registered_contacts[n.id] == nil then
                local ok, cid = pcall(vise.gameui.phone_contact_add, tostring(n.name or "Cidadao"), tostring(n.occupation or "Leonida"), contacts_icon_key)
                if ok and type(cid) == "number" and cid ~= 0 then
                    registered_contacts[n.id] = cid
                end
            end
        end
    end

    if social_app_id ~= nil then
        local pressed, _ = vise.gameui.phone.app_poll(social_app_id)
        if type(pressed) == "number" and pressed > 0 then
            open_dark_tab(3) -- LeonidaGram tab
        end
    end
    if news_app_id ~= nil then
        local pressed, _ = vise.gameui.phone.app_poll(news_app_id)
        if type(pressed) == "number" and pressed > 0 then
            open_dark_tab(4) -- Noticias & Fofocas tab
        end
    end
    if contacts_app_id ~= nil then
        local pressed, _ = vise.gameui.phone.app_poll(contacts_app_id)
        if type(pressed) == "number" and pressed > 0 then
            open_dark_tab(2) -- Cidadaos & Vozes tab
        end
    end

    for npc_id, cid in pairs(registered_contacts) do
        local sel, _ = vise.gameui.phone_contact_poll(cid)
        if type(sel) == "number" and sel > 0 then
            State.send_cmd("send_sms", { npc_id = npc_id, body = "Vem comigo agora, to precisando de reforco!" })
        end
    end
end)

vise.on_unload(function(_reason)
    if social_app_id ~= nil then pcall(vise.gameui.phone.app_remove, social_app_id) end
    if news_app_id ~= nil then pcall(vise.gameui.phone.app_remove, news_app_id) end
    if contacts_app_id ~= nil then pcall(vise.gameui.phone.app_remove, contacts_app_id) end
    for _, cid in pairs(registered_contacts) do
        pcall(vise.gameui.phone_contact_remove, cid)
    end
    if social_icon_key ~= nil then pcall(vise.gameui.picture_release, social_icon_key) end
    if news_icon_key ~= nil then pcall(vise.gameui.picture_release, news_icon_key) end
    if contacts_icon_key ~= nil then pcall(vise.gameui.picture_release, contacts_icon_key) end
    State.unbind_events()
end)

vise.log("[LeonidaAlive v1.2.0] Celular nativo carregado com icones PNG + abas ui_kit (vise-apps ready).")
