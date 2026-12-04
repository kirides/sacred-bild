-- Rebalancing combat arts from a mod, and its in-game test (Sacred.exe -gear-auto -gear-load=N -gear-mods=arttunetest).
-- Not shipped. The three knobs:
--   damage per art level   gear.data.abilities (base + per level of a record), or any curve in a `damage` handler
--   animation / cast speed gear.on('motion.speed', ...)
--   buff duration          gear.on('effect.start', ...)
if not gear.auto then return end
local A = gear.auto
local passed, failed = 0, 0
local function check(name, ok, detail)
    if ok then passed = passed + 1 else failed = failed + 1 end
    print(('AT %s %s%s'):format(ok and 'PASS' or 'FAIL', name, detail ~= nil and (': ' .. tostring(detail)) or ''))
end

local speed_of, seconds_of = 1, 1       -- the factors under test
local watched                           -- the hero under test
local motions, effects = {}, {}

gear.on('motion.speed', function(m)
    if m.id ~= watched then return end
    motions[#motions + 1] = ('slot=%d art=%s speed=%.2f'):format(m.slot, tostring(m.art), m.speed)
    if m.art then return speed_of end
end)
gear.on('effect.start', function(e)
    if e.creature ~= watched then return end
    effects[#effects + 1] = {effect = e.effect, source = e.source, value = e.value, seconds = e.seconds}
    e.seconds = e.seconds * seconds_of
end)
-- A damage curve of its own: Hard Hit (1001) gains 5 % more damage per art level.
gear.on('damage', function(hit)
    local c = hit.attacker ~= 0 and gear.world.object(hit.attacker)
    local art = c and c:action() == 'ability' and c:casting()
    local known = art == 1001 and c:ability(art)
    if known then return math.floor(hit.damage * (1 + 0.05 * known.level)) end
end)

-- Orders the art and returns how long the hero was busy with it, and the actions it went through.
local function cast(c, art)
    gear.wait_until(function() local a = c:ability(art); return a and a.ready end, 90)
    gear.wait(1.5)
    motions, effects = {}, {}
    local idle = c:action()
    if not c:order_ability(art, c) then return nil end
    if not gear.wait_until(function() return c:action() ~= idle end, 5) then return nil end
    local before = c:type()
    local from, seen = gear.time(), {[tostring(c:action())] = true}
    gear.wait_until(function() seen[tostring(c:action())] = true; return c:action() == idle end, 20)
    local took = gear.time() - from
    gear.wait(1)
    local names = {}
    for n in pairs(seen) do names[#names + 1] = n end
    print(('AT   art %d: %.2f s, type %s -> %s, went through %s, %d motions'):format(art, took, tostring(before), tostring(c:type()), table.concat(names, ','), #motions))
    return took
end

local function longest(c, source)
    local best = 0
    for _, e in ipairs(c:effects() or {}) do
        if e.source == source and e.scale > best then best = e.scale end
    end
    return best
end

local function dump(c, label)
    for _, e in ipairs(c:effects() or {}) do
        print(('AT   %s entry %d source %d value %.3f left %.2f'):format(label, e.effect, e.source, e.value, e.scale))
    end
end

-- Casts `art` at speed and duration factors; `toggle`: a form, cast once more afterwards to change back.
local function run(c, art, speed, seconds, toggle)
    speed_of, seconds_of = speed, seconds
    local took = cast(c, art)
    print(('AT art %d speed x%g duration x%g: %.2f s; %s'):format(art, speed, seconds, took or -1, table.concat(motions, ' | ')))
    for _, e in ipairs(effects) do
        print(('AT   effect.start %d source %d value %.3f seconds %.2f'):format(e.effect, e.source, e.value, e.seconds))
    end
    dump(c, 'after')
    local left = longest(c, art)
    speed_of, seconds_of = 1, 1
    if toggle then cast(c, art) end
    return took, left
end

local function recruit(class, art)
    local c = gear.party.recruit(class, {experience = 120000})
    check(class .. ' recruited', c ~= nil)
    if not c then return end
    watched = c.id
    if not c:ability(art) then c:learn(art, 1) end
    gear.wait(3)
    return c
end

-- Speed: the same transformation at x1, x3 and x0.5, changing back (unmeasured) in between.
local function forms(class, art)
    local c = recruit(class, art)
    if not c then return end
    local normal, took = c:type(), {}
    for _, f in ipairs({1, 3, 0.5}) do
        for try = 1, 3 do
            if c:type() == normal then break end
            cast(c, art)
            gear.wait(2)
        end
        speed_of = f
        took[f] = cast(c, art)
        speed_of = 1
        print(('AT %s %d x%g: %s s; %s'):format(class, art, f, tostring(took[f]), table.concat(motions, ' | ')))
        gear.wait(2)
    end
    check(class .. ' x3 is faster', took[1] and took[3] and took[3] < took[1] * 0.5, ('%s -> %s'):format(tostring(took[1]), tostring(took[3])))
    check(class .. ' x0.5 is slower', took[1] and took[0.5] and took[0.5] > took[1] * 1.5, ('%s -> %s'):format(tostring(took[1]), tostring(took[0.5])))
    watched = nil
end

-- Duration: what a buff leaves behind at x1 and x3.
local function buff(class, art)
    local c = recruit(class, art)
    if not c then return end
    local left = {}
    for _, f in ipairs({1, 3}) do
        seconds_of = f
        cast(c, art)
        gear.wait(1)
        print(('AT %s %d duration x%g, overlay %s'):format(class, art, f, table.concat({tostring(gear.buffs.overlay(c))}, ' ')))
        for _, e in ipairs(effects) do
            print(('AT   effect.start %d source %d value %.3f seconds %.2f'):format(e.effect, e.source, e.value, e.seconds))
        end
        dump(c, 'after')
        left[f] = longest(c, art)
        seconds_of = 1
        for _, e in ipairs(c:effects() or {}) do c:remove_effect(e.effect) end
        gear.wait(2)
    end
    check(class .. ' ' .. art .. ' lasts three times as long', left[1] > 0 and left[3] > left[1] * 2.5, ('%.1f -> %.1f'):format(left[1], left[3]))
    watched = nil
end

gear.task(function()
    A.wait_for_menu(120)
    if not A.wait_for_game(180) then A.quit(1) return end
    gear.wait(3)
    for _, s in ipairs({{forms, 'vampiress', 1022}, {forms, 'daemon', 1097}, {buff, 'seraphim', 21}, {buff, 'battlemage', 2}}) do
        local ok, why = pcall(s[1], s[2], s[3])
        if not ok then check(s[2] .. ' ran', false, why) end
    end
    print(('AT %d passed, %d failed'):format(passed, failed))
    A.quit(failed == 0 and 0 or 1)
end)
