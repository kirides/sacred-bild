-- Test of gear.pfx.attach, gear.pfx.bind and the `pfx` of a gear.sets tier (Sacred.exe -gear-auto -gear-load=N -gear-mods=itempfx):
-- an aura follows the hero and stops on detach; a hammer type of the mod's own makes a thunder emitter while the hero wears it (put on, taken off by
-- another weapon); a set tier with `pfx` keeps a mist while 2 pieces are worn. Screenshots go to GearAutomation\<instance>.
if not gear.auto then return end
local A, W, S = gear.auto, gear.world, gear.sets
local res = {passed = 0, failed = 0}
local function check(n, ok, d)
    if ok then res.passed = res.passed + 1 else res.failed = res.failed + 1 end
    print((ok and 'PASS ' or 'FAIL ') .. n .. (d ~= nil and (': ' .. tostring(d)) or ''))
end
local K = W.ENUMS.item_kind
local function base_of(word, kind)
    for _, r in ipairs(gear.data.object_types:search(word, 80)) do
        if r.kind == kind then return r.id end
    end
end
local function count_key(c, key)
    local n = 0
    for _, a in ipairs(gear.pfx.attached(c)) do if a.key == key then n = n + 1 end end
    return n
end
local function keys(c)
    local t = {}
    for _, a in ipairs(gear.pfx.attached(c)) do t[#t + 1] = a.key end
    return table.concat(t, ',')
end

local MIST, THUNDER = 31, 32
gear.pfx.emitter{id = MIST, texture = 'PARTICLE_GLOW01.TGA', rate = 30, life = {1.2, 2}, size = {14, 26}, size_end = 2, speed = {5, 15}, elevation = 60,
    spread = 90, radius = 60, height = 10, color_start = 0x40C020, color_end = 0x102008, alpha = 0.5, fade_in = 0.2, fade_out = 0.6}
gear.pfx.emitter{id = THUNDER, texture = 'PARTICLE_GLOW01.TGA', rate = 45, life = {0.15, 0.4}, size = {4, 10}, speed = {30, 90}, spread = 180, radius = 14,
    color_start = 0xE0F0FF, color_end = 0x3050FF, alpha = 1, fade_in = 0.05, fade_out = 0.5}

gear.task(function()
    A.wait_for_menu(120)
    if not A.wait_for_game(180) then A.quit(1) return end
    gear.wait(3)
    local hero = W.hero()

    -- 1. attach / detach by hand
    check('bad key refused', not pcall(gear.pfx.attach, hero, MIST, {}))
    check('attach', gear.pfx.attach(hero, MIST, {key = 'itempfx:hand', height = 20}))
    check('registry shows it', count_key(hero, 'itempfx:hand') == 1, keys(hero))
    check('same attach again changes nothing', gear.pfx.attach(hero, MIST, {key = 'itempfx:hand', height = 20}) and count_key(hero, 'itempfx:hand') == 1)
    gear.wait(1.5)
    A.screenshot('hand-mist')
    check('detach', gear.pfx.detach(hero, 'itempfx:hand') == true)
    check('registry empty', count_key(hero, 'itempfx:hand') == 0, keys(hero))
    check('unknown emitter refused', gear.pfx.attach(hero, 999, {key = 'itempfx:bad'}) == nil)

    -- 2. a weapon of the mod's own on a wolf: thunder while it is carried
    local hammer = base_of('HAMMER', K.WEAPON) or base_of('MACE', K.WEAPON) or base_of('SWORD', K.WEAPON)
    check('weapon base found', hammer, tostring(hammer))
    check('define_type 6160', gear.inv.define_type(6160, hammer, 0))
    gear.pfx.bind{id = 'thunder', emitter = THUNDER, height = 55, item = 6160, who = 'all'}
    local hx, hy = hero:position()
    local wolf = assert(W.spawn('WOLF.GRN', hx + 150, hy + 100))
    local wolf2 = assert(W.spawn('WOLF.GRN', hx + 150, hy - 100))
    local function give(c, type_id, slot)
        local it = assert(W.spawn(type_id, hx + 40, hy + 40))
        check('carry ' .. type_id, c:carry(slot, it))
        gear.wait(1.2)
    end
    give(wolf, 6160, K and W.ENUMS.equipment_slot.WEAPON)
    do local t = {} for _, e in ipairs(wolf:carried() or {}) do t[#t + 1] = e.slot .. '=' .. e.item.type end print('wolf carries: ' .. table.concat(t, ' ') .. ' (weapon slot enum ' .. tostring(W.ENUMS.equipment_slot.WEAPON) .. ')') end
    check('thunder is attached to the wolf with the hammer', count_key(wolf, 'bind:itempfx:thunder') == 1, keys(wolf))
    check('not to the other wolf', count_key(wolf2, 'bind:itempfx:thunder') == 0, keys(wolf2))
    gear.wait(1)
    A.screenshot('thunder-on')

    -- 3. the hero: a bind on the item type its weapon has (no event needed: it is looked at when defined)
    local wtype
    for _, e in ipairs(hero:equipment() or {}) do if e.slot == W.ENUMS.equipment_slot.WEAPON then wtype = e.item.type end end
    check('hero has a weapon', wtype ~= nil, tostring(wtype))
    gear.pfx.bind{id = 'hero_weapon', emitter = THUNDER, height = 50, item = wtype}
    check('hero weapon glow attached', count_key(hero, 'bind:itempfx:hero_weapon') == 1, keys(hero))
    gear.wait(1)
    A.screenshot('hero-weapon')
    check('unbind', gear.pfx.unbind('hero_weapon'))
    check('hero weapon glow detached', count_key(hero, 'bind:itempfx:hero_weapon') == 0, keys(hero))

    -- 4. a set tier with pfx
    local a, b = base_of('HELM', K.HELMET), base_of('AMULET', K.AMULET)
    check('define set pieces', gear.inv.define_type(6161, a, 0) and gear.inv.define_type(6162, b, 0))
    S.define{id = 'pest', name = 'Pest Lord', pieces = {6161, 6162}, bonuses = {[2] = {stats = {resist_poison = 30}, pfx = {emitter = MIST, height = 20}}}}
    give(wolf2, 6161, W.ENUMS.equipment_slot.HEAD)
    check('one piece: no mist', count_key(wolf2, 'bind:itempfx:set:pest:2') == 0, keys(wolf2))
    give(wolf2, 6162, W.ENUMS.equipment_slot.AMULET_1)
    check('two pieces: mist', count_key(wolf2, 'bind:itempfx:set:pest:2') == 1, keys(wolf2))
    gear.wait(1.5)
    A.screenshot('pest-mist')

    -- 5. removing the creature ends its emitters
    wolf:remove()
    gear.wait(1)
    check('a removed creature has no attachment left', #gear.pfx.attached(wolf) == 0, keys(wolf))

    print(('PASSED %d FAILED %d'):format(res.passed, res.failed))
    A.write('itempfx.json', gear.json.encode(res))
    A.quit(res.failed == 0 and 0 or 1)
end)
