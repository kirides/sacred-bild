-- gear.sets: item sets with bonuses for two, three, four ... worn pieces, like the game's own set items. Shipped inside Sacred Gear
-- and run once per mod, in the mod's own environment (so `gear` below is the mod's). It only uses the public API (gear.buffs,
-- gear.party, gear.ui, gear.every, gear.on).
--
-- The game's own set bonuses are code (a switch over its set ids), so a new set is made here: a poll reads what each of the player's
-- heroes wears, counts the pieces of every set and keeps one Gear buff per reached tier. A tier is cumulative: with 3 pieces worn the
-- bonuses of 2 and 3 pieces both apply. A panel beside the game's item tooltip lists the set's pieces (worn ones green) and bonuses.

local S = {}

local ui, buffs = gear.ui, gear.buffs
local sets, order = {}, {}        -- id -> definition, in definition order
local by_type = {}                -- item type -> set definition
local worn = {}                   -- creature id -> {[set id] = {types worn, n}}
local started = false
local enabled_panel = true

local LABELS = {
    resist_physical = 'physical resistance', resist_fire = 'fire resistance', resist_magic = 'magic resistance',
    resist_poison = 'poison resistance', attack_factor = 'attack', speed_factor = 'speed', armor_factor = 'armour',
    regen_factor = 'regeneration', art_regen_factor = 'combat art regeneration', attack_speed = 'attack speed',
    cast_speed = 'cast speed', move_speed = 'movement speed',
}

local function label(name)
    return LABELS[name] or (tostring(name):gsub('_', ' '))
end

local function number(v)
    if v == math.floor(v) then return tostring(math.floor(v)) end
    local t = ('%.2f'):format(v):gsub('0+$', ''):gsub('%.$', '')
    return t
end

-- The words of a tier when it has no `text`: one line per value.
local function tier_lines(t)
    if t.text then return type(t.text) == 'table' and t.text or {t.text} end
    local lines = {}
    local function add(map, fmt)
        local names = {}
        for name in pairs(map or {}) do names[#names + 1] = name end
        table.sort(names, function(a, b) return tostring(a) < tostring(b) end)
        for _, name in ipairs(names) do lines[#lines + 1] = fmt(name, map[name]) end
    end
    add(t.stats, function(n, v) return ('%s%s %s'):format(v >= 0 and '+' or '', number(v), label(n)) end)
    add(t.factors, function(n, v) return ('%s%s%% %s'):format(v >= 1 and '+' or '', number((v - 1) * 100), label(n)) end)
    add(t.speeds, function(n, v) return ('%s%s %s'):format(v >= 0 and '+' or '', number(v), label(n)) end)
    add(t.speed_factors, function(n, v) return ('%s%s%% %s'):format(v >= 1 and '+' or '', number((v - 1) * 100), label(n)) end)
    if #lines == 0 then lines[1] = t.name or t.description or '' end
    return lines
end

-- sets.define{id = 'ember', name = 'Ember Regalia', pieces = {6150, 6151, 6152, 6153},
--   bonuses = {[2] = {stats = {resist_fire = 40}}, [4] = {factors = {armor_factor = 1.2}, text = 'Fire shield'}}}
-- `pieces` are item types (any, the game's own or `gear.inv.define_type` ones), or `{type = , name = 'shown in the panel'}`; `bonuses` is keyed by the number of worn pieces,
-- each a buff body (`stats`, `factors`, `speeds`, `speed_factors`, `overlay` as `gear.buffs.define`) with an optional `text`
-- (a string or lines) shown in the panel instead of the generated one. Only different piece types count (two worn rings of one
-- type are one piece). A piece belongs to one set: defining another set with it takes it over. Returns the definition.
function S.define(def)
    assert(type(def) == 'table' and type(def.id) == 'string' and def.id ~= '', 'a set needs an id')
    assert(type(def.pieces) == 'table' and #def.pieces > 0, 'a set needs pieces (item types)')
    assert(type(def.bonuses) == 'table', 'a set needs bonuses')
    local d = {id = def.id, name = def.name or def.id, pieces = {}, tiers = {}, color = def.color}
    d.names = {}
    for _, t in ipairs(def.pieces) do
        local name
        if type(t) == 'table' then t, name = t.type, t.name end
        assert(type(t) == 'number' and t == math.floor(t), 'pieces are item types (integers) or {type = , name = }')
        d.pieces[#d.pieces + 1] = t
        d.names[t] = name
    end
    for n, b in pairs(def.bonuses) do
        assert(type(n) == 'number' and n == math.floor(n) and n >= 1 and n <= #d.pieces, 'a bonus is keyed by a piece count from 1 to ' .. #d.pieces)
        assert(type(b) == 'table', 'a bonus is a table')
        d.tiers[#d.tiers + 1] = {count = n, text = b.text, lines = tier_lines(b), buff = 'set_' .. def.id .. '_' .. n,
            body = {stats = b.stats, factors = b.factors, speeds = b.speeds, speed_factors = b.speed_factors, overlay = b.overlay}}
    end
    table.sort(d.tiers, function(a, b) return a.count < b.count end)
    for _, tier in ipairs(d.tiers) do
        local body = tier.body
        buffs.define({id = tier.buff, name = d.name .. ' (' .. tier.count .. ')', stats = body.stats, factors = body.factors,
            speeds = body.speeds, speed_factors = body.speed_factors, overlay = body.overlay})
    end
    if not sets[d.id] then order[#order + 1] = d.id end
    sets[d.id] = d
    by_type = {}
    for _, id in ipairs(order) do
        for _, t in ipairs(sets[id].pieces) do by_type[t] = sets[id] end
    end
    return d
end

-- The set an item type belongs to, or nil.
function S.of(type_id) return by_type[type_id] end

function S.definitions()
    local out = {}
    for _, id in ipairs(order) do out[#out + 1] = sets[id] end
    return out
end

-- How many pieces of the set the creature wears, and which ones (item types): count, list. Creatures that are no heroes: 0.
function S.count(creature, set_id)
    local set = type(set_id) == 'table' and set_id or sets[set_id]
    if not set then return 0, {} end
    local eq = creature:equipment() or creature:carried()
    local have = {}
    for _, e in ipairs(eq or {}) do have[e.item.type] = true end
    local list = {}
    for _, t in ipairs(set.pieces) do if have[t] then list[#list + 1] = t end end
    return #list, list
end

-- The sets the creature wears at least one piece of: {set = definition, count = n, pieces = {types}}.
function S.active(creature)
    local out = {}
    local w = worn[creature.id]
    for _, id in ipairs(order) do
        local e = w and w[id]
        if e and e.n > 0 then out[#out + 1] = {set = sets[id], count = e.n, pieces = e.types} end
    end
    return out
end

local function key_of(set, tier) return 'sets:' .. set.id .. ':' .. tier.count end

-- Brings the buffs of one creature in line with what it wears now. Stateless on purpose: it compares the tier buffs the creature has
-- with the ones it should have, so a savegame load (which ends every buff), a creature that was replaced, an unequip or a change of
-- the definitions can neither leave a bonus behind nor stack one (a buff has one key per tier, applying it again replaces it).
local function update(c)
    local eq = c:equipment() or c:carried()
    if not eq then return false end
    local have = {}
    for _, e in ipairs(eq) do have[e.item.type] = true end
    local present = {}
    for _, b in ipairs(buffs.list(c)) do
        if type(b.key) == 'string' and b.key:find('^sets:') then present[b.key] = true end
    end
    local w = {}
    for _, id in ipairs(order) do
        local set = sets[id]
        local types = {}
        for _, t in ipairs(set.pieces) do if have[t] then types[#types + 1] = t end end
        w[id] = {n = #types, types = types}
        for _, tier in ipairs(set.tiers) do
            local key = key_of(set, tier)
            if tier.count <= #types then
                if not present[key] then buffs.apply(c, 'set_' .. id .. '_' .. tier.count, {key = key}) end
            elseif present[key] then
                buffs.remove(c, key)
            end
            present[key] = nil
        end
    end
    -- tiers of a set this mod no longer defines (or of a tier that was dropped)
    for key in pairs(present) do
        local id = key:match('^sets:(.+):%d+$')
        if id and sets[id] then buffs.remove(c, key) end
    end
    worn[c.id] = w
    return true
end

local function heroes()
    local ok, list = pcall(gear.party.heroes)
    return ok and list or {}
end

local extra = {}                  -- creatures a mod asked to watch (creature id -> creature)

local function poll()
    for _, h in ipairs(heroes()) do pcall(update, h) end
    local ok, mercs = pcall(gear.party.mercenaries)
    for _, m in ipairs(ok and mercs or {}) do pcall(update, m) end
    for id, c in pairs(extra) do
        local ok, alive = pcall(update, c)
        if not ok or not alive then extra[id] = nil end
    end
end

-- Keeps the bonuses of any creature (a monster, an NPC that carries gear) in line with what it carries, until the game ends.
-- The player's heroes and mercenaries are always watched.
function S.watch(creature) extra[creature.id] = creature end

-- Draws the panel of the hovered item's set beside the game's tooltip.
local LINE, PAD = 15, 10
local function draw()
    if not enabled_panel then return end
    local item, tx, ty, tw, th = ui.hovered_item()
    local set = item and by_type[item.type]
    if not set or not tx then return end
    local leader = heroes()[1]
    local w = leader and worn[leader.id] and worn[leader.id][set.id]
    local have = {}
    for _, t in ipairs(w and w.types or {}) do have[t] = true end
    local n = w and w.n or 0
    local gold, green, grey = ui.rgba(240, 200, 110, 255), ui.rgba(120, 220, 120, 255), ui.rgba(140, 140, 140, 255)
    local rows = {{('%s (%d/%d)'):format(set.name, n, #set.pieces), set.color or gold, true}}
    for _, t in ipairs(set.pieces) do
        rows[#rows + 1] = {set.names[t] or ('Item ' .. t), have[t] and green or grey}
    end
    rows[#rows + 1] = false
    for _, tier in ipairs(set.tiers) do
        local on = n >= tier.count
        for i, text in ipairs(tier.lines) do
            rows[#rows + 1] = {(i == 1 and ('(%d) '):format(tier.count) or '     ') .. text, on and green or grey}
        end
    end
    local width = 0
    for _, r in ipairs(rows) do
        if r then width = math.max(width, (ui.text_size(r[1], {size = 12, bold = r[3]}) or 0)) end
    end
    local inset = ui.native.insets()
    local pw = width + 2 * PAD + inset.left + inset.right
    local ph = #rows * LINE + 2 * PAD + inset.top + inset.bottom
    local x, y = ui.tooltip_anchor(pw, ph)
    if not x then return end
    ui.native.frame(x, y, pw, ph, {layer = 'top'})
    local ly = y + inset.top + PAD
    for _, r in ipairs(rows) do
        if r then
            ui.text(r[1], x + inset.left + PAD, ly, {color = r[2], size = 12, bold = r[3], layer = 'top'})
        end
        ly = ly + LINE
    end
end

-- Applies what is worn right away (the poll does it every half second anyway).
function S.refresh() poll() end

-- Switches the tooltip panel on or off (default on).
function S.panel(on) enabled_panel = on and true or false end

local function start()
    if started then return end
    started = true
    gear.every(0.5, poll)
    gear.on('draw', draw)
    -- What a creature puts on or takes off updates it at once (the poll stays as the safety net).
    local function changed(e) if e.creature then pcall(update, e.creature) end end
    gear.on('item.equip', changed)
    gear.on('item.unequip', changed)
    -- A savegame load or a new game ends every buff: the next poll finds the tiers missing and applies them again.
end

local define = S.define
function S.define(def)
    local d = define(def)
    start()
    return d
end

return S
