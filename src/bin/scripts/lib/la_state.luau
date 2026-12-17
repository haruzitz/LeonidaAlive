--!strict
-- Shared reactive state synchronized with LeonidaAlive.asi via VISE Event Bus.
-- Preserves live feed/news/NPC/voice state across hot-reloads via vise.hot.

export type SharedState = {
    lang: string,
    density: number,
    ambient_voice: boolean,
    vision_enabled: boolean,
    lock_target: any,
    hud_toggle_seq: number,
    open_tab_req: number,
    text_chat_seq: number,
    text_chat_target_name: string,
    text_chat_target_gender: string,
    text_chat_target_role: string,
    text_chat_target_id: string,
    active_tab: number,
    hud_phase: string,
    target_name: string,
    subtitle: string,
    keys: { any },
    routes: { any },
    voices: { any },
    npcs: { any },
    posts: { any },
    news: { any },
    gossip: { any },
    messages: { any },
}

local M = {}

local restored = vise.hot.take()
local state: SharedState = if type(restored) == "table"
    then restored :: SharedState
    else {
        lang = "pt-BR",
        density = 45,
        ambient_voice = true,
        vision_enabled = true,
        lock_target = nil,
        hud_toggle_seq = 0,
        open_tab_req = 0,
        text_chat_seq = 0,
        text_chat_target_name = "Cidadão Próximo",
        text_chat_target_gender = "male",
        text_chat_target_role = "Morador",
        text_chat_target_id = "",
        active_tab = 1,
        hud_phase = "idle",
        target_name = "",
        subtitle = "",
        keys = {},
        routes = {},
        voices = {},
        npcs = {},
        posts = {},
        news = {},
        gossip = {},
        messages = {},
    }

if state.ambient_voice == nil then state.ambient_voice = true end
if state.vision_enabled == nil then state.vision_enabled = true end
if state.hud_toggle_seq == nil then state.hud_toggle_seq = 0 end
if state.open_tab_req == nil then state.open_tab_req = 0 end
if state.text_chat_seq == nil then state.text_chat_seq = 0 end
if state.text_chat_target_gender == nil then state.text_chat_target_gender = "male" end
if state.text_chat_target_role == nil then state.text_chat_target_role = "Morador" end
if state.voices == nil then state.voices = {} end
if state.routes == nil then state.routes = {} end

vise.hot.keep(function()
    return state
end)

function M.get(): SharedState
    return state
end

function M.send_cmd(cmd: string, payload: { [string]: any }?)
    local msg: { [string]: any } = if type(payload) == "table" then table.clone(payload) else {}
    msg.cmd = cmd
    vise.events.emit("leonida_alive:cmd", msg)
end

local tokens: { number } = {}

function M.bind_events(on_phone_sync: ((kind: string, payload: any) -> ())?)
    if #tokens > 0 then
        return
    end
    table.insert(tokens, vise.events.on("leonida_alive:config", function(p: any)
        if type(p) ~= "table" then return end
        if type(p.language) == "string" then state.lang = p.language end
        if type(p.city_life_density) == "number" then state.density = p.city_life_density end
        if type(p.ambient_voice_enabled) == "boolean" then state.ambient_voice = p.ambient_voice_enabled end
        if type(p.vision_enabled) == "boolean" then state.vision_enabled = p.vision_enabled end
    end))
    table.insert(tokens, vise.events.on("leonida_alive:lock_target", function(p: any)
        if type(p) == "table" and p.active == true then
            state.lock_target = p
        else
            state.lock_target = nil
        end
    end))
    table.insert(tokens, vise.events.on("leonida_alive:hud_state", function(p: any)
        if type(p) ~= "table" then return end
        if type(p.phase) == "string" then state.hud_phase = p.phase end
        if type(p.target_name) == "string" then state.target_name = p.target_name end
        if type(p.subtitle) == "string" then state.subtitle = p.subtitle end
    end))
    table.insert(tokens, vise.events.on("leonida_alive:key_health", function(p: any)
        if type(p) ~= "table" then return end
        if type(p.keys) == "table" then state.keys = p.keys end
        if type(p.routes) == "table" then state.routes = p.routes end
    end))
    table.insert(tokens, vise.events.on("leonida_alive:world_sim", function(p: any)
        if type(p) ~= "table" then return end
        if type(p.npcs) == "table" then state.npcs = p.npcs end
        if type(p.posts) == "table" then state.posts = p.posts end
        if type(p.news) == "table" then state.news = p.news end
        if type(p.gossip) == "table" then state.gossip = p.gossip end
        if type(p.voices) == "table" then state.voices = p.voices end
    end))
    table.insert(tokens, vise.events.on("leonida_alive:toggle_hud", function(_p: any)
        state.hud_toggle_seq += 1
    end))
    table.insert(tokens, vise.events.on("leonida_alive:open_tab", function(p: any)
        if type(p) == "table" and type(p.tab) == "number" then
            state.open_tab_req = p.tab
        end
    end))
    table.insert(tokens, vise.events.on("leonida_alive:toggle_text_chat", function(p: any)
        if type(p) == "table" then
            if type(p.target_name) == "string" and p.target_name ~= "" then
                state.text_chat_target_name = p.target_name
            end
            if type(p.target_gender) == "string" and p.target_gender ~= "" then
                state.text_chat_target_gender = p.target_gender
            end
            if type(p.target_role) == "string" and p.target_role ~= "" then
                state.text_chat_target_role = p.target_role
            end
            if type(p.target_id) == "string" then
                state.text_chat_target_id = p.target_id
            end
        end
        state.text_chat_seq += 1
    end))
    table.insert(tokens, vise.events.on("leonida_alive:phone_sync", function(p: any)
        if type(p) ~= "table" then return end
        local kind = tostring(p.kind or "")
        local data = p.payload
        if kind == "social_post" and type(data) == "table" then
            table.insert(state.posts, 1, data)
            if #state.posts > 20 then table.remove(state.posts) end
        elseif kind == "breaking_news" and type(data) == "table" then
            table.insert(state.news, 1, data)
            if #state.news > 15 then table.remove(state.news) end
        elseif kind == "sms" and type(data) == "table" then
            table.insert(state.messages, 1, data)
            if #state.messages > 25 then table.remove(state.messages) end
        end
        if on_phone_sync then
            on_phone_sync(kind, data)
        end
    end))
end

function M.unbind_events()
    for _, tok in ipairs(tokens) do
        vise.events.off(tok)
    end
    table.clear(tokens)
end

return M
