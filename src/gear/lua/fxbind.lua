-- gear.pfx.bind: keeps an attached emitter (gear.pfx.attach) on a creature for as long as a condition holds: a weapon model's glow while the weapon
-- is worn, an aura while a set bonus is reached. Shipped inside Sacred Gear and run once per mod, in the mod's own environment (so `gear` below is
-- the mod's). It only uses the public API (gear.pfx, gear.party, gear.on).
--
-- Event driven, nothing polls: the engine works a creature's values out anew when it puts an item on or takes one off, when a savegame restores
-- its equipment and when it levels (the event `creature.stats`); each time the binds are compared with what is attached (gear.pfx.attached) and
-- the difference is made: attach what is wanted and missing, detach what is there and no longer wanted. The comparison keeps no state of its own,
-- so a savegame load (which ends every emitter with its carrier object), a creature that was replaced, an unequip or a changed definition can
-- neither leave an emitter behind nor stack one: the attachment has one key per bind. In a network game the computer that simulates a hero decides
-- (`creature:owned_here()`); attach and detach reach the other computers as packets (docs/GearPfx.md), who draw the emitter on their copy of the hero.

local B = {}

local binds, order = {}, {}        -- id -> definition, in definition order
local started = false

local function key_of(id) return 'bind:' .. gear.mod.id .. ':' .. id end

local function types_of(item)
    if item == nil then return nil end
    if type(item) == 'number' then return {[item] = true} end
    local set = {}
    for _, t in ipairs(item) do set[t] = true end
    return set
end

-- Whether the condition of a bind holds for the creature now.
local function holds(b, c)
    if b.when then
        local ok, r = pcall(b.when, c)
        return ok and r and true or false
    end
    local eq = c:equipment() or c:carried()
    for _, e in ipairs(eq or {}) do
        if b.items[e.item.type] and (not b.slot or e.slot == b.slot) then return true end
    end
    return false
end

local function relevant(b, c)
    if not c:owned_here() then return false end
    return b.who == 'all' or c:is_hero()
end

-- Brings the attachments of one creature in line with the binds.
local function update(c)
    if not c or not c:exists() then return end
    local have = {}
    local prefix = key_of('')
    for _, a in ipairs(gear.pfx.attached(c)) do
        if a.key:sub(1, #prefix) == prefix then have[a.key] = a end
    end
    for _, id in ipairs(order) do
        local b = binds[id]
        local key = key_of(id)
        local now = have[key]
        have[key] = nil
        if relevant(b, c) and holds(b, c) then
            if not now or now.emitter ~= b.emitter or now.height ~= b.height or now.scale ~= b.scale then
                local ok, err = gear.pfx.attach(c, b.emitter, {key = key, height = b.height, scale = b.scale})
                if not ok then gear.log('gear.pfx.bind ' .. id .. ': ' .. tostring(err)) end
            end
        elseif now then
            gear.pfx.detach(c, key)
        end
    end
    -- the bind of a definition that is gone
    for key in pairs(have) do gear.pfx.detach(c, key) end
end

local function heroes()
    local ok, list = pcall(gear.party.heroes)
    local out = ok and list or {}
    local ok2, mercs = pcall(gear.party.mercenaries)
    for _, m in ipairs(ok2 and mercs or {}) do out[#out + 1] = m end
    return out
end

-- Puts one creature (a monster that was given gear with `creature:carry`, which raises no event) or, without an argument, the player's heroes and
-- mercenaries in line with their binds. Everything else happens by itself, on events.
function B.refresh(creature)
    if creature then return pcall(update, creature) end
    for _, h in ipairs(heroes()) do pcall(update, h) end
end

local function start()
    if started then return end
    started = true
    gear.on('creature.stats', function(e) pcall(update, e.creature) end)
end

-- bind{id = 'thunder', emitter = 7, height = 40, scale = 1, item = 6150}
--   id       the bind's name in this mod (1 to 40 characters); the attachment's key is made from it and the mod's id
--   emitter  a gear.pfx.emitter id
--   height   how far above the creature's position the emitter sits (default 0); scale multiplies the emitter's sizes and speeds
--   item     an item type, or a list of them: the emitter is there while the creature wears one of them (`slot`: only in that equipment slot)
--   when     instead of `item`: a function(creature) -> boolean, looked at whenever the creature's values change (equipment, level, a loaded game)
--   who      'heroes' (default: the heroes this computer simulates, mercenaries included) or 'all' (any creature this computer simulates)
-- Returns the definition. Defining an id again replaces it.
function B.bind(def)
    assert(type(def) == 'table', 'bind takes a table')
    assert(type(def.id) == 'string' and #def.id >= 1 and #def.id <= 40, 'a bind needs an id (1 to 40 characters)')
    assert(type(def.emitter) == 'number', 'a bind needs an emitter (gear.pfx.emitter id)')
    assert(def.when ~= nil or def.item ~= nil, 'a bind needs `item` (an item type or list) or `when` (a function)')
    assert(def.when == nil or type(def.when) == 'function', '`when` is a function(creature) -> boolean')
    assert(def.who == nil or def.who == 'heroes' or def.who == 'all', "`who` is 'heroes' or 'all'")
    local b = {id = def.id, emitter = def.emitter, height = def.height or 0, scale = def.scale or 1, when = def.when, who = def.who or 'heroes',
        items = types_of(def.item), slot = def.slot}
    assert(def.when or next(b.items), '`item` is an item type or a non-empty list of them')
    if not binds[b.id] then order[#order + 1] = b.id end
    binds[b.id] = b
    start()
    B.refresh()
    return b
end

-- Removes a bind: its emitters are detached from the creatures this computer simulates.
function B.unbind(id)
    if not binds[id] then return false end
    binds[id] = nil
    for i, v in ipairs(order) do if v == id then table.remove(order, i) break end end
    B.refresh()
    return true
end

function B.definitions()
    local out = {}
    for _, id in ipairs(order) do out[#out + 1] = binds[id] end
    return out
end

return B
