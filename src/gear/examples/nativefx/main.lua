-- Captures the game's own item effects (a torch's fire, the magic beam) next to a mod's gear.pfx.item_effect (the Thunderbringer of the item-effects mod), on gladiators that
-- stand idle and then swing at wolves (Sacred.exe -gear-auto -gear-load=N -gear-mods=item-effects,nativefx). Screenshots go to GearAutomation\<instance>.
if not gear.auto then return end
local A, W = gear.auto, gear.world
local res = {passed = 0, failed = 0}
local function check(n, ok, d)
    if ok then res.passed = res.passed + 1 else res.failed = res.failed + 1 end
    print((ok and 'PASS ' or 'FAIL ') .. n .. (d ~= nil and (': ' .. tostring(d)) or ''))
end
gear.task(function()
    A.wait_for_menu(120)
    if not A.wait_for_game(180) then A.quit(1) return end
    gear.wait(4)
    local hero = W.hero()
    local hx, hy = hero:position()
    local rows = {{5632, 'torch'}, {3072, 'beam'}, {6180, 'thunderbringer'}}
    local fighters, wolves = {}, {}
    for i, r in ipairs(rows) do
        local g = assert(W.spawn(2, hx + 160 + 20 * i, hy - 240 + 170 * i))
        g:copy_allegiance(hero)
        local item = assert(W.spawn(r[1], hx + 40, hy + 40))
        check('carry ' .. r[2], g:carry(W.ENUMS.equipment_slot.WEAPON, item))
        local wolf = assert(W.spawn('WOLF.GRN', hx + 160 + 20 * i + 70, hy - 240 + 170 * i))
        wolf:set_modifiers{health = 60}
        local en = {}
        for f = 0, 15 do wolf:set_allegiance{faction = f, aggressive = true}; if g:is_enemy(wolf) then en[#en + 1] = f end end
        print('enemy factions ' .. table.concat(en, ','))
        wolf:set_allegiance{faction = en[1] or 6, aggressive = true}
        fighters[i], wolves[i] = g, wolf
        print(('faction gladiator %s wolf %s enemy %s'):format(tostring((g:allegiance())), tostring((wolf:allegiance())), tostring(g:is_enemy(wolf))))
    end
    gear.wait(2)
    A.screenshot('idle')
    for i = 1, #rows do print('order_attack', i, fighters[i]:order_attack(wolves[i]), wolves[i]:order_attack(fighters[i])) end
    for frame = 1, 30 do
        if frame % 4 == 0 then print('action', fighters[1]:action(), fighters[2]:action(), fighters[3]:action(), wolves[1]:hp(), wolves[2]:hp(), wolves[3]:hp()) end
        gear.wait(0.1)
        A.screenshot(('swing-%02d'):format(frame))
    end
    print(('PASSED %d FAILED %d'):format(res.passed, res.failed))
    A.quit(res.failed == 0 and 0 or 1)
end)
