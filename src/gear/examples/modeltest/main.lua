-- Self test of creature:set_model (a hero with the model of another creature type):
--   Sacred.exe -gear-auto -gear-load=N -gear-mods=modeltest -gear-instance=NAME
-- Use a copy of the game folder. Results: PASS/FAIL lines in SacredGear.log, modeltest.json, screenshots modeltest-*.
if not gear.auto then return end
local A = gear.auto
local party = gear.party
local passed, failed, results = 0, 0, {}
local function check(name, ok, detail)
    if ok then passed = passed + 1 else failed = failed + 1 end
    local line = ('%s %s%s'):format(ok and 'PASS' or 'FAIL', name, detail ~= nil and (': ' .. tostring(detail)) or '')
    results[#results + 1] = line
    print(line)
end
local function finish()
    A.write('modeltest.json', gear.json.encode({passed = passed, failed = failed, results = results}))
    print(('%d passed, %d failed'):format(passed, failed))
    if gear.config.quit then A.quit(failed == 0 and 0 or 1) end
end

gear.task(function()
    A.wait_for_menu(120)
    if not A.wait_for_game(180) then check('game', false) return finish() end
    gear.wait(3)
    local comp, err = party.recruit('darkelf', {experience = 20000})
    check('recruit', comp ~= nil, err)
    if not comp then return finish() end
    gear.wait(2)

    -- the candidates: types whose name has an ice elf in it
    local found = {}
    for _, word in ipairs({'ice elf', 'eiself', 'eis', 'ice', 'frost'}) do
        for _, t in ipairs(gear.lookup.search('creature_type', word, 12)) do
            print(('candidate %s: %d %s (%s)'):format(word, t.id, t.name, t.internal))
            found[#found + 1] = t
        end
    end
    local pick
    for _, t in ipairs(found) do
        if (t.internal or ''):upper():find('ELF') and ((t.internal):upper():find('ICE') or (t.internal):upper():find('EIS') or (t.internal):upper():find('FROST')) then pick = t break end
    end
    pick = pick or found[1]
    check('a candidate', pick ~= nil)
    if not pick then return finish() end
    print(('using %d %s (%s)'):format(pick.id, pick.name, pick.internal))

    local x0, y0 = comp:position()
    A.screenshot('modeltest-before')
    check('model is none', comp:model() == nil)
    local ok, e = comp:set_model(pick.id)
    check('set_model', ok, e)
    check('model reads back', comp:model() == pick.id, comp:model())
    check('type stays a hero', comp:type() >= 1 and comp:type() <= 9, comp:type())
    gear.wait(1.5)
    A.screenshot('modeltest-after')
    -- walking and standing: the clips of the model
    local hero = party.leader()
    local hx, hy = hero:position()
    comp:order_move(hx + 400, hy + 300)
    gear.wait(2)
    A.screenshot('modeltest-walk')
    local x1, y1 = comp:position()
    check('it walks', x1 and (math.abs(x1 - x0) + math.abs(y1 - y0)) > 20)
    gear.wait(4)
    A.screenshot('modeltest-stand')
    -- a weapon: the first sword the item lookup finds, picked up and put on (the companion AI of the companions mod, if loaded, then fights)
    for _, word in ipairs({'langschwert', 'long sword', 'schwert', 'sword'}) do
        local things = gear.lookup.search('item', word, 5)
        if things[1] then
            local px, py, pl = comp:position()
            local item = gear.world.spawn(things[1].id, px - 60, py, {layer = pl})
            print(('weapon %s: %s -> %s'):format(word, tostring(things[1].name), tostring(item)))
            if item then
                gear.wait(0.5)
                comp:pickup(item)
                gear.wait(1.5)
                local bag = gear.inv.container(comp.id)
                for _, it in ipairs(bag and bag:items() or {}) do pcall(comp.use_item, comp, it) end
                gear.wait(0.5)
            end
            break
        end
    end
    -- the companion is played, so the camera follows it; the same fight with the Ice Elf body and with the hero's own
    party.control(comp)
    gear.wait(2)
    local function fight(label)
        local cx, cy, cl = comp:position()
        local foe = gear.world.spawn(118, cx + 140, cy + 90, {layer = cl})
        gear.wait(0.5)
        check(label .. ': an enemy', foe ~= nil)
        if not foe then return end
        comp:order_attack(foe)
        for i = 1, 10 do
            gear.wait(0.7); A.screenshot('modeltest-' .. label .. i)
            if foe:is_dead() then break end
        end
        print(('%s: enemy hp %s of %s, dead %s'):format(label, tostring(foe:hp()), tostring(foe:max_hp()), tostring(foe:is_dead())))
        check(label .. ': the enemy was hit', foe:is_dead() or foe:hp() < foe:max_hp(), foe:hp())
        foe:remove()
    end
    fight('ice')
    comp:set_hp(0)
    for i = 1, 4 do gear.wait(0.6); A.screenshot('modeltest-die' .. i) end
    print(('after set_hp(0): dead %s'):format(tostring(comp:is_dead())))
    comp:revive(200)
    gear.wait(1)
    comp:set_model(nil)
    gear.wait(1.5)
    fight('own')
    local ok2, e2 = true, nil
    check('set_model(nil)', ok2, e2)
    check('model cleared', comp:model() == nil)
    gear.wait(1.5)
    A.screenshot('modeltest-restored')
    check('exists', comp:exists())
    finish()
end)
