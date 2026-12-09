-- gear.lookup: find a "thing" of the game by typing a few letters. Shipped inside Sacred Gear and run once per mod, in the mod's own
-- environment (so `gear` below is the mod's). Nothing here is special: it only uses the public API (gear.data, gear.ui, gear.text).
--
--   * kinds: a kind is a list of things (items, creatures, abilities, or what a mod registers) with a name to show and the
--     words to search; `search` ranks them for a text, forgiving (see `words` and `score`).
--   * a picker: `open` shows a small search window; the player types, picks a thing and the callback `select` gets it and
--     answers what the lookup should return; `pick` does the same inside a task and returns it.

local ui = gear.ui
local L = {}

-- ---- forgiving matching -------------------------------------------------------------------------------------------------

local FOLD = {
    ['ä'] = 'a', ['Ä'] = 'a', ['ö'] = 'o', ['Ö'] = 'o', ['ü'] = 'u', ['Ü'] = 'u', ['ß'] = 'ss',
    ['à'] = 'a', ['á'] = 'a', ['â'] = 'a', ['ã'] = 'a', ['å'] = 'a', ['è'] = 'e', ['é'] = 'e', ['ê'] = 'e', ['ë'] = 'e',
    ['ì'] = 'i', ['í'] = 'i', ['î'] = 'i', ['ï'] = 'i', ['ò'] = 'o', ['ó'] = 'o', ['ô'] = 'o', ['õ'] = 'o',
    ['ù'] = 'u', ['ú'] = 'u', ['û'] = 'u', ['ñ'] = 'n', ['ç'] = 'c', ['ý'] = 'y',
    ['À'] = 'a', ['Á'] = 'a', ['Â'] = 'a', ['È'] = 'e', ['É'] = 'e', ['Ê'] = 'e', ['Ì'] = 'i', ['Í'] = 'i',
    ['Ò'] = 'o', ['Ó'] = 'o', ['Ù'] = 'u', ['Ú'] = 'u', ['Ñ'] = 'n', ['Ç'] = 'c',
}

function L.words(text)
    local s = tostring(text or '')
    s = s:gsub('[\195][\128-\191]', function(c) return FOLD[c] or c end):lower()
    local list = {}
    for w in s:gmatch('[%w]+') do list[#list + 1] = w end
    return list
end

local function distance(a, b, limit)
    local la, lb = #a, #b
    if math.abs(la - lb) > limit then return limit + 1 end
    local prev = {}
    for j = 0, lb do prev[j] = j end
    for i = 1, la do
        local cur = {[0] = i}
        local best = cur[0]
        for j = 1, lb do
            local cost = a:byte(i) == b:byte(j) and 0 or 1
            local v = math.min(prev[j] + 1, cur[j - 1] + 1, prev[j - 1] + cost)
            cur[j] = v
            if v < best then best = v end
        end
        if best > limit then return limit + 1 end
        prev = cur
    end
    return prev[lb]
end

local function subsequence(q, w)
    local at = 1
    for i = 1, #q do
        local found = w:find(q:sub(i, i), at, true)
        if not found then return false end
        at = found + 1
    end
    return true
end

local function strict_score(q, w)
    if w == q then return 100 end
    if w:sub(1, #q) == q then return 85 - math.min(20, #w - #q) end
    if w:find(q, 1, true) then return 60 end
    return 0
end

local function loose_score(q, w)
    if #q >= 4 then
        local d = math.min(distance(q, w, 1), distance(q, w:sub(1, #q), 1))
        if d <= 1 then return 45 end
    end
    if #q >= 4 and #w <= #q * 2 and subsequence(q, w) then return 25 end
    return 0
end

function L.score(query, words)
    local qs = type(query) == 'table' and query or L.words(query)
    if #qs == 0 then return 0 end
    local total = 0
    for _, q in ipairs(qs) do
        local best = 0
        for _, w in ipairs(words) do
            local s = strict_score(q, w)
            if s > best then best = s end
        end
        if best == 0 then
            for _, w in ipairs(words) do
                local s = loose_score(q, w)
                if s > best then best = s end
            end
        end
        if best == 0 then return nil end
        total = total + best
    end
    return total / #qs
end

-- ---- kinds ------------------------------------------------------------------------------------------------------------------

local kinds = {}

function L.register(kind, def)
    assert(type(kind) == 'string' and kind ~= '', 'kind must be a name')
    assert(type(def) == 'table' and type(def.things) == 'function', 'def.things must be a function that returns the things')
    kinds[kind] = {label = def.label or kind, things = def.things, name = def.name, text = def.text, detail = def.detail, cache = nil}
end

function L.kinds()
    local list = {}
    for name in pairs(kinds) do list[#list + 1] = name end
    table.sort(list)
    return list
end

-- The things of a kind, each with `name` (what the picker shows), once (the list is kept; `refresh` drops it).
local function loaded(kind)
    local k = kinds[kind]
    assert(k, 'unknown lookup kind ' .. tostring(kind))
    if not k.cache then
        local list = k.things() or {}
        local cache = {}
        for i, thing in ipairs(list) do
            local shown = k.name and k.name(thing) or thing.name or tostring(thing.id or i)
            cache[i] = {thing = thing, shown = tostring(shown), words = L.words(k.text and k.text(thing) or shown)}
        end
        k.cache = cache
    end
    return k.cache, k
end

function L.refresh(kind)
    if kinds[kind] then kinds[kind].cache = nil end
end

-- The things of `kind` that match `text`, best first (all of them in their own order for an empty text). `filter(thing)` may
-- leave things out. Returns the things.
function L.search(kind, text, limit, filter)
    local cache = loaded(kind)
    limit = limit or 50
    local qs = L.words(text)
    local out = {}
    if #qs == 0 then
        for _, e in ipairs(cache) do
            if not filter or filter(e.thing) then
                out[#out + 1] = e.thing
                if #out >= limit then break end
            end
        end
        return out
    end
    local scored = {}
    for i, e in ipairs(cache) do
        local s = L.score(qs, e.words)
        if s and (not filter or filter(e.thing)) then scored[#scored + 1] = {e = e, score = s, order = i} end
    end
    table.sort(scored, function(a, b)
        if a.score ~= b.score then return a.score > b.score end
        local la, lb = #a.e.words, #b.e.words
        if la ~= lb then return la < lb end
        return a.order < b.order
    end)
    for i = 1, math.min(#scored, limit) do out[i] = scored[i].e.thing end
    return out
end

function L.name(kind, thing)
    local k = kinds[kind]
    assert(k, 'unknown lookup kind ' .. tostring(kind))
    return tostring(k.name and k.name(thing) or thing.name or thing.id)
end

-- ---- built-in kinds ---------------------------------------------------------------------------------------------------------

local ITEM_KINDS = {[5] = true, [6] = true, [8] = true, [13] = true, [17] = true, [18] = true, [19] = true, [20] = true, [21] = true,
    [22] = true, [23] = true, [24] = true, [25] = true, [29] = true}
local KIND_MONSTER = 3
local SKIP = {grn = true, fem = true, mal = true, male = true, female = true, new = true, old = true, big = true, small = true,
    med = true, tiny = true, var = true, npc = true, boss = true, spawn = true, anim = true, ani = true}

-- Equipment item types, named as the game's tooltip shows them (the player's language). {id, name, internal, kind}
L.register('item', {
    label = 'Items',
    things = function()
        local list, types = {}, gear.data.object_types
        for id = 1, 0x7E5F do
            local kind = types:kind(id)
            if ITEM_KINDS[kind] then
                local internal, shown = types:name(id), types:display_name(id)
                if internal and shown then list[#list + 1] = {id = id, name = shown, internal = internal, kind = kind} end
            end
        end
        return list
    end,
    text = function(t) return t.name .. ' ' .. t.internal end,
    detail = function(t) return t.internal end,
})

-- Creatures as words of the monster types' names (ORC_WARRIOR.GRN: orc, warrior): {word, name, count, types = {ids}}.
-- `word` is what gear.drops, bounties and the like can match on.
L.register('creature', {
    label = 'Creatures',
    things = function()
        local by, list, types = {}, {}, gear.data.object_types
        for id = 1, 0x7E5F do
            if types:kind(id) == KIND_MONSTER then
                local name = types:name(id)
                if name then
                    local seen = {}
                    for w in name:lower():gmatch('%a+') do
                        if #w >= 3 and not SKIP[w] and not seen[w] then
                            seen[w] = true
                            local e = by[w]
                            if not e then
                                e = {word = w, name = w:gsub('^%l', string.upper), count = 0, types = {}, names = {}}
                                by[w] = e
                                list[#list + 1] = e
                            end
                            e.count = e.count + 1
                            e.types[#e.types + 1] = id
                            local shown = types:display_name(id)
                            if shown then
                                e.shown_set = e.shown_set or {}
                                if not e.shown_set[shown] then e.shown_set[shown] = true; e.names[#e.names + 1] = shown end
                            end
                        end
                    end
                end
            end
        end
        table.sort(list, function(a, b) return a.word < b.word end)
        return list
    end,
    text = function(t) return t.word .. ' ' .. table.concat(t.names, ' ') end,
    detail = function(t) return t.count .. (t.count == 1 and ' type' or ' types') end,
})

-- Single creature types by name (the player's language and the internal one): {id, name (localized, else internal), internal}.
-- What a bounty or event picks when it means one kind of creature: save `id`, never the name.
L.register('creature_type', {
    label = 'Creature types',
    things = function()
        local list, types = {}, gear.data.object_types
        for id = 1, 0x7E5F do
            if types:kind(id) == KIND_MONSTER then
                local internal = types:name(id)
                if internal then list[#list + 1] = {id = id, name = types:label(id), internal = internal} end
            end
        end
        return list
    end,
    text = function(t) return t.name .. ' ' .. t.internal end,
    detail = function(t) return t.internal end,
})

-- Abilities (combat arts and spells), named in the game's texts: {id, name, kind = 'combat_art' | 'spell'}.
L.register('ability', {
    label = 'Abilities',
    things = function()
        local list, abilities = {}, gear.data.abilities
        for _, id in ipairs(abilities:ids()) do
            local a = abilities[id]
            local text = a and gear.text.get(a.name_text)
            if text and text ~= '' then list[#list + 1] = {id = id, name = text, kind = a.kind} end
        end
        return list
    end,
    detail = function(t) return t.kind end,
})

-- ---- a text field -----------------------------------------------------------------------------------------------------------

local focus = nil          -- id of the text field that takes the keys

-- A one-line text field (the keyboard needs the game's focus; a controller uses the lists around it). Returns the new text,
-- and true when Enter was pressed. The field with the focus keeps the game's keys away while it is on screen.
function L.text_field(id, x, y, w, text, opts)
    opts = opts or {}
    local r = ui.region('lookup-f:' .. id, x, y, w, 20, {tooltip = opts.tooltip})
    if r.clicked then focus = id end
    if opts.focus and focus == nil then focus = id end
    local active = focus == id
    ui.rect(x, y, w, 20, ui.rgba(0, 0, 0, active and 220 or 140))
    ui.frame(x, y, w, 20, active and ui.rgba(240, 200, 110, 230) or ui.rgba(200, 170, 90, 140), 1)
    ui.text(text .. ((active and math.floor(gear.time() * 2) % 2 == 0) and '|' or ''), x + 4, y + 3, {size = 12, width = w - 8})
    local entered = false
    if active then
        local typed = ui.typed()
        if typed ~= '' then text = (text .. typed):sub(1, opts.max or 60) end
        if ui.key_pressed(8) and #text > 0 then
            local cut = #text
            while cut > 1 and text:byte(cut) >= 0x80 and text:byte(cut) < 0xC0 do cut = cut - 1 end
            text = text:sub(1, cut - 1)
        end
        if ui.key_pressed('enter') then entered = true end
        if ui.key_pressed('escape') then focus = nil end
    end
    return text, entered
end

function L.focused() return focus end
function L.unfocus() focus = nil end

-- ---- the picker -------------------------------------------------------------------------------------------------------------

local picker = nil         -- the open picker: {kind, opts, text, results, index, doc}
local drawing = false

local MAX_ROWS = 60

-- The picker is an RmlUi document in the game's thin tooltip frame (the one of the item comparison): a column (title, hint, search field, a
-- scrolling list, a foot with the note and the button), so nothing is placed by hand and nothing reaches outside the frame.
local MARKUP = [[<rml><head><style>
body { width: 100%; }
.lk { position: absolute; display: flex; flex-direction: column; width: 440dp; padding: 8dp; background-color: #0c0c14f2; font-size: 13dp; color: #e6e6e6; }
.lk-title { flex: none; margin: 2dp 4dp 4dp 4dp; font-size: 15dp; color: #f0c860; }
.lk-hint { flex: none; margin: 0 4dp 6dp 4dp; font-size: 11dp; color: #a9a9b4; }
input.lk-field { flex: none; display: block; box-sizing: border-box; width: auto; margin: 0 4dp 8dp 4dp; padding: 4dp 6dp; background-color: #0c0c14; border: 1dp #8c7440; color: #ffffff; }
.lk-list { flex: 0 1 auto; box-sizing: border-box; min-height: 48dp; max-height: 252dp; margin: 0 4dp; overflow-y: auto; border: 1dp #ffffff30; }
.lk-none { padding: 6dp 8dp; color: #ff9090; }
button.lk-row { display: block; box-sizing: border-box; width: 100%; height: 24dp; margin: 0; padding: 0 8dp; border: 0; background-color: transparent; color: #e6e6e6; font-size: 13dp; line-height: 24dp; text-align: left; white-space: nowrap; overflow: hidden; }
button.lk-row:hover, button.lk-row:focus { background-color: #ffffff18; color: #ffe030; }
button.lk-row.on { background-color: #4a3f2a; color: #ffd780; }
.lk-foot { flex: none; display: flex; flex-direction: row; align-items: center; margin: 8dp 4dp 0 4dp; }
.lk-note { flex: 1 1 auto; min-width: 0; margin-right: 8dp; font-size: 11dp; color: #a9a9b4; }
.lk-foot button { flex: none; }
</style></head><body data-model="model">
<div id="lk" class="window lk">
<div class="lk-title">{{ title }}</div>
<div class="lk-hint">Type a few letters of the name. Several words in any order, typos are fine.</div>
<input id="lk-text" type="text" class="lk-field"/>
<div id="lk-list" class="lk-list" data-nav-scroll>
<div data-if="none" class="lk-none">Nothing matches</div>
<button data-for="r : rows" data-attr-id="r.id" class="lk-row" data-class-on="r.on">{{ r.label }}</button>
</div>
<div class="lk-foot"><div class="lk-note">{{ note }}</div><button id="lk-close" class="game-button">{{ close_label }}</button></div>
</div>
</body></rml>]]

local function close(p, cancelled)
    if picker ~= p then return end
    picker = nil
    focus = nil
    ui.capture_keys(false)
    if p.doc then p.doc:close() end
    if p.opts.closed then p.opts.closed(cancelled) end
end

local function choose(p, thing)
    local opts = p.opts
    local result = thing
    if opts.select then
        result = opts.select(thing)
        if result == false then return end              -- the callback refuses: the picker stays open
        if result == nil then result = thing end
    end
    if opts.done then opts.done(result, thing) end
    if not opts.multi then close(p, false) end
end

-- The rows and the note for the current results.
local function refresh_model(p)
    local m = p.doc.model
    local rows = {}
    local k = kinds[p.kind]
    for i, thing in ipairs(p.results) do
        if i > MAX_ROWS then break end
        local detail = k.detail and k.detail(thing)
        rows[i] = {id = 'lk-r' .. i, label = L.name(p.kind, thing) .. (detail and ('   (' .. detail .. ')') or ''), on = i == p.index}
    end
    m.rows = rows
    m.none = #p.results == 0
    m.note = #p.results > MAX_ROWS and ('%d matches: Up and Down scroll, or type more'):format(#p.results) or ''
end

local function search(p, text)
    p.text = text
    p.results = L.search(p.kind, text, MAX_ROWS, p.opts.filter)
    p.index = math.min(math.max(p.index or 1, 1), math.max(#p.results, 1))
    if p.doc then refresh_model(p) end
end

local function open_document(p)
    local doc, err = ui.rml.load_string(MARKUP, {dp = true, model = {title = p.opts.title or ('Find: ' .. (kinds[p.kind] and kinds[p.kind].label or p.kind)),
        rows = {}, none = false, note = '', close_label = p.opts.multi and 'Done' or 'Cancel'}})
    if not doc then gear.log('lookup: the picker document failed: ' .. tostring(err)) return false end
    p.doc = doc
    doc:on('#lk-text', 'change', function(e)
        if picker == p and e.params and e.params.value ~= nil and tostring(e.params.value) ~= p.text then
            p.index = 1
            search(p, tostring(e.params.value))
        end
    end)
    doc:on('.lk-row', 'click', function(e)
        local i = tonumber(tostring(e.current):match('^lk%-r(%d+)$'))
        if picker == p and i and p.results[i] then choose(p, p.results[i]) end
    end)
    doc:on('#lk-close', 'click', function() close(p, not p.opts.multi) end)
    doc:value('#lk-text', p.text)
    search(p, p.text)
    return true
end

local function draw_picker()
    local p = picker
    if not p then return end
    if not p.doc and not open_document(p) then close(p, true) return end
    local doc = p.doc
    ui.capture_keys(true)
    -- keys: the list's selection, Enter takes it, Escape cancels
    local moved = false
    if ui.key_pressed('down') then p.index = math.min(math.min(#p.results, MAX_ROWS), p.index + 1); moved = true end
    if ui.key_pressed('up') then p.index = math.max(1, p.index - 1); moved = true end
    if ui.key_pressed('escape') then close(p, true) return end
    if ui.key_pressed('enter') and p.results[p.index] then choose(p, p.results[p.index]) if picker ~= p then return end end
    if moved then
        refresh_model(p)
        local row = doc:query('#lk-r' .. p.index)
        local list = doc:query('#lk-list')
        local rr, lr = row and row:rect(), list and list:rect()
        if rr and lr then
            local top = list:scroll()
            if rr.y < lr.y then list:scroll(top - (lr.y - rr.y)) elseif rr.y + rr.h > lr.y + lr.h then list:scroll(top + (rr.y + rr.h - lr.y - lr.h)) end
        end
    end
    if not p.focused then p.focused = true; local f = doc:query('#lk-text'); if f then f:focus(true) end end
    -- centred in the screen: the window's size is known once it is laid out
    local r = doc:query('#lk'):rect()
    if r then
        local l, t, rr, b = ui.screen()
        doc:style('#lk', 'left', ('%ddp'):format(math.floor((l + rr - r.w) / 2 + 0.5)))
        doc:style('#lk', 'top', ('%ddp'):format(math.floor((t + b - r.h) / 2 + 0.5)))
    end
    doc:draw({layer = 'top', modal = true})
end

-- Opens the picker for `kind` ('item', 'creature', 'ability' or a registered kind). opts:
--   title        the window's title
--   text         the text the search starts with
--   filter(thing)  false leaves a thing out
--   select(thing)  called with the thing that was chosen; what it returns is the lookup's result (nil: the thing itself,
--                  false: refused, the picker stays open)
--   done(result, thing)  called with that result
--   multi        keep the picker open after a choice (for adding several things); the Done button closes it
--   closed(cancelled)    called when the picker is gone
function L.open(kind, opts)
    assert(kinds[kind], 'unknown lookup kind ' .. tostring(kind))
    opts = opts or {}
    if picker then close(picker, true) end
    picker = {kind = kind, opts = opts, text = opts.text or '', index = 1}
    focus = 'picker'
    if not drawing then
        drawing = true
        gear.on('draw', function() draw_picker() end)
    end
end

function L.is_open() return picker ~= nil end

function L.close() if picker then close(picker, true) end end

-- Inside a task (`gear.task`): opens the picker and waits for the choice. Returns the result of `select` (or the thing), nil when
-- the player cancelled.
function L.pick(kind, opts)
    opts = opts or {}
    local finished, value = false, nil
    local done, closed = opts.done, opts.closed
    local o = {}
    for k, v in pairs(opts) do o[k] = v end
    o.multi = false
    o.done = function(result, thing) value, finished = result, true if done then done(result, thing) end end
    o.closed = function(cancelled) finished = true if closed then closed(cancelled) end end
    L.open(kind, o)
    gear.wait_until(function() return finished end, 3600)
    return value
end

return L
