--!strict
-- Leonida Alive v1.3.0 Unified Native Phone App via vise.gameui.phone (compatible with or without vise-apps).
-- Registers ONE clean unified tile ("Leonida Alive") opening LeonidaGram / News / Contacts in dark ui_kit tabs.
-- Strictly < 256 KB.

local I18N = require("la_i18n")
local State = require("la_state")

local ICON_MAIN_PATH = "media/la_social.png"
local main_icon_key: (string | number)? = nil
local unified_app_id: number? = nil
local retry_timer = 0.0
local registered_contacts: { [string]: number } = {}

local function try_load_optional_icon(current: (string | number)?, rel_path: string, tex_name: string): (string | number)?
    if current ~= nil then
        return current
    end
    local ok, key, _err = pcall(vise.gameui.picture_load, rel_path, tex_name)
    if ok and (type(key) == "string" or type(key) == "number") and key ~= 0 and key ~= "" then
        return key
    end
    return nil
end

local function open_unified_dark_menu(tab_index: number)
    vise.events.emit("leonida_alive:open_tab", { tab = tab_index })
end

State.bind_events(function(kind: string, data: any)
    if not vise.gameui.available() then return end
    local st = State.get()
    if kind == "social_post" and type(data) == "table" then
        pcall(vise.gameui.phone.feed_post, tostring(data.author_name or "LeonidaGram"), tostring(data.body or ""), main_icon_key)
    elseif kind == "breaking_news" and type(data) == "table" then
        pcall(vise.gameui.notice, "banner", I18N.t(st.lang, "breaking"), tostring(data.headline or ""), main_icon_key, 5.0)
    elseif kind == "sms" and type(data) == "table" then
        local who = tostring(data.npc_name or "Contato")
        pcall(vise.gameui.phone.message_send, who, tostring(data.body or ""))
        pcall(vise.gameui.notice, "toast", I18N.t(st.lang, "new_sms") .. " " .. who, tostring(data.body or ""), main_icon_key, 4.0)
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
        main_icon_key = try_load_optional_icon(main_icon_key, ICON_MAIN_PATH, "la_social")

        if unified_app_id == nil then
            local ok, id = pcall(vise.gameui.phone.app_add, "la_leonida_alive", "Leonida Alive", main_icon_key)
            if ok and type(id) == "number" and id ~= 0 then
                unified_app_id = id
            end
        end

        for i = 1, math.min(5, #st.npcs) do
            local n = st.npcs[i]
            if type(n) == "table" and type(n.id) == "string" and registered_contacts[n.id] == nil then
                local ok, cid = pcall(vise.gameui.phone_contact_add, tostring(n.name or "Cidadao"), tostring(n.occupation or "Leonida"), main_icon_key)
                if ok and type(cid) == "number" and cid ~= 0 then
                    registered_contacts[n.id] = cid
                end
            end
        end
    end

    if unified_app_id ~= nil then
        local pressed, _ = vise.gameui.phone.app_poll(unified_app_id)
        if type(pressed) == "number" and pressed > 0 then
            open_unified_dark_menu(3) -- Opens LeonidaGram alongside Noticias & Cidadaos tabs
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
    if unified_app_id ~= nil then
        pcall(vise.gameui.phone.app_remove, unified_app_id)
    end
    for _, cid in pairs(registered_contacts) do
        pcall(vise.gameui.phone_contact_remove, cid)
    end
    if main_icon_key ~= nil then
        pcall(vise.gameui.picture_release, main_icon_key)
    end
    State.unbind_events()
end)

vise.log("[LeonidaAlive v1.3.0] App unificado 'Leonida Alive' registrado no celular.")
