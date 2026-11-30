-- gear.sets: item sets with bonuses for two, three, four ... worn pieces, like the game's own set items. Shipped inside Sacred Gear
-- and run once per mod, in the mod's own environment (so `gear` below is the mod's). It only uses the public API (gear.buffs,
-- gear.party, gear.ui, gear.on).
--
-- The game's own set bonuses are code (a switch over its set ids), so a new set is made here: when a creature puts an item on or takes
-- one off or a savegame restores it (all of them end in the engine working the creature's values out anew: the event `creature.stats`),
-- and when a set is defined, the pieces of every set the creature wears are counted and one Gear buff per reached tier is kept.
-- Nothing polls. A tier is cumulative: with 3 pieces worn the
-- bonuses of 2 and 3 pieces both apply. A panel beside the game's item tooltip lists the set's pieces (worn ones green) and bonuses.

local S = {}

local ui, buffs = gear.ui, gear.buffs
local sets, order = {}, {}        -- id -> definition, in definition order
local by_type = {}                -- item type -> set definition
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
-- each a buff body (`stats`, `factors`, `speeds`, `speed_factors`, `overlay` as `gear.buffs.define`) and/or a `pfx = {emitter = id, height = , scale = }`
-- (an emitter of `gear.pfx.emitter` that follows the wearer while the tier is reached, see gear.pfx.attach), with an optional `text`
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
        if b.pfx ~= nil then
            assert(type(b.pfx) == 'table' and type(b.pfx.emitter) == 'number', 'a bonus `pfx` is {emitter = a gear.pfx.emitter id, height = , scale = }')
        end
        d.tiers[#d.tiers + 1] = {count = n, pfx = b.pfx, text = b.text, lines = tier_lines(b), buff = 'set_' .. def.id .. '_' .. n,
            body = {stats = b.stats, factors = b.factors, speeds = b.speeds, speed_factors = b.speed_factors, overlay = b.overlay}}
    end
    table.sort(d.tiers, function(a, b) return a.count < b.count end)
    for _, tier in ipairs(d.tiers) do
        local body = tier.body
        buffs.define({id = tier.buff, name = d.name .. ' (' .. tier.count .. ')', stats = body.stats, factors = body.factors,
            speeds = body.speeds, speed_factors = body.speed_factors, overlay = body.overlay})
    end
    if sets[d.id] then
        for _, old in ipairs(sets[d.id].tiers) do
            if old.pfx then gear.pfx.unbind('set:' .. d.id .. ':' .. old.count) end
        end
    else
        order[#order + 1] = d.id
    end
    sets[d.id] = d
    -- an emitter a tier keeps on its wearer (an aura): a bind that holds while that many pieces are worn
    for _, tier in ipairs(d.tiers) do
        if tier.pfx then
            local count = tier.count
            gear.pfx.bind({id = 'set:' .. d.id .. ':' .. count, emitter = tier.pfx.emitter, height = tier.pfx.height, scale = tier.pfx.scale, who = 'all',
                when = function(c) return (S.count(c, d)) >= count end})
        end
    end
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
    for _, id in ipairs(order) do
        local n, list = S.count(creature, id)
        if n > 0 then out[#out + 1] = {set = sets[id], count = n, pieces = list} end
    end
    return out
end

local function key_of(set, tier) return 'sets:' .. set.id .. ':' .. tier.count end

-- Brings the buffs of one creature in line with what it wears now. Stateless on purpose: it compares the tier buffs the creature has
-- with the ones it should have, so a savegame load (which ends every buff), a creature that was replaced, an unequip or a change of
-- the definitions can neither leave a bonus behind nor stack one (a buff has one key per tier, applying it again replaces it).
-- Feedback guard. A tier buff changes the creature's values, which the engine works out anew (`creature.stats`), which looks at the
-- creature again. That settles after one more look because the look only changes anything when the worn pieces changed, which
-- values cannot do by themselves; should a set and some other mod's rule still flip a creature back and forth, the creature is left
-- alone for a few seconds after too many changes in one second (logged once).
local churn = {}                  -- creature id -> {since = os.clock() of the window's start, n = changes in it, mute = os.clock() until which it is left alone}
local CHURN_MAX, CHURN_WINDOW, CHURN_MUTE = 24, 1.0, 5.0
local warned = false

local function churn_allowed(id)
    local now = os.clock()
    local c = churn[id]
    if not c then c = {since = now, n = 0, mute = 0}; churn[id] = c end
    if now < c.mute then return false end
    if now - c.since > CHURN_WINDOW then c.since, c.n = now, 0 end
    return true
end

local function churn_note(id)
    local c = churn[id]
    c.n = c.n + 1
    if c.n > CHURN_MAX then
        c.mute = os.clock() + CHURN_MUTE
        c.since, c.n = c.mute, 0
        if not warned then
            warned = true
            gear.log('gear.sets: creature ' .. id .. ' changed its set bonuses more than ' .. CHURN_MAX .. ' times in a second; left alone for ' .. CHURN_MUTE .. ' s')
        end
    end
end

local tracked = {}                -- creature id -> true: it had a tier buff of ours (so it is looked at even when it wears no piece now)

local function update(c, force)
    local eq = c:equipment() or c:carried()
    if not eq then return false end
    local have, any = {}, false
    for _, e in ipairs(eq) do
        have[e.item.type] = true
        if by_type[e.item.type] then any = true end
    end
    if not any and not tracked[c.id] and not force then return true end   -- nothing of a set worn, nothing of ours to take off: no more calls
    if not churn_allowed(c.id) then return true end
    local present = {}
    for _, b in ipairs(buffs.list(c)) do
        if type(b.key) == 'string' and b.key:find('^sets:') then present[b.key] = true end
    end
    local desired = false
    for _, id in ipairs(order) do
        local set = sets[id]
        local types = {}
        for _, t in ipairs(set.pieces) do if have[t] then types[#types + 1] = t end end
        for _, tier in ipairs(set.tiers) do
            local key = key_of(set, tier)
            if tier.count <= #types then
                desired = true
                if not present[key] then buffs.apply(c, 'set_' .. id .. '_' .. tier.count, {key = key}); churn_note(c.id) end
            elseif present[key] then
                buffs.remove(c, key)
                churn_note(c.id)
            end
            present[key] = nil
        end
    end
    -- tiers of a set this mod no longer defines (or of a tier that was dropped)
    for key in pairs(present) do
        local id = key:match('^sets:(.+):%d+$')
        if id and sets[id] then buffs.remove(c, key); churn_note(c.id) end
    end
    tracked[c.id] = desired or nil
    return true
end

local function heroes()
    local ok, list = pcall(gear.party.heroes)
    return ok and list or {}
end

-- Every creature that matters at a game start: the player's heroes and the mercenaries.
local function update_all()
    for _, h in ipairs(heroes()) do pcall(update, h, true) end
    local ok, mercs = pcall(gear.party.mercenaries)
    for _, m in ipairs(ok and mercs or {}) do pcall(update, m, true) end
end

-- Puts the bonuses of one creature (a monster that was given gear with `creature:carry`, which raises no event) or, without an argument,
-- of the player's heroes and mercenaries in line with what they wear now. Everything else happens by itself, on events.
function S.refresh(creature)
    if creature then return pcall(update, creature, true) end
    update_all()
end
S.watch = S.refresh

-- Draws the panel of the hovered item's set beside the game's tooltip.
local LINE, PAD = 15, 10
local function draw()
    if not enabled_panel then return end
    local item, tx, ty, tw, th = ui.hovered_item()
    local set = item and by_type[item.type]
    if not set or not tx then return end
    local leader = heroes()[1]
    local n, worn_types = 0, {}
    if leader then n, worn_types = S.count(leader, set) end
    local have = {}
    for _, t in ipairs(worn_types) do have[t] = true end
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

-- Switches the tooltip panel on or off (default on).
function S.panel(on) enabled_panel = on and true or false end

local function start()
    if started then return end
    started = true
    gear.on('draw', draw)
    -- The engine worked a creature's values out anew: what it wears changed (items on or off, a loaded savegame, a level).
    gear.on('creature.stats', function(e) pcall(update, e.creature) end)
    -- A buff of ours ended (a load, or something removed it): look again at its creature.
    gear.on('buff.ended', function(creature, key)
        if type(key) == 'string' and key:find('^sets:') and creature then pcall(update, creature) end
    end)
end

local define = S.define
function S.define(def)
    local d = define(def)
    start()
    update_all()
    return d
end

return S
