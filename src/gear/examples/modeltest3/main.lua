if not gear.auto then return end
local A = gear.auto
local function finish() A.write('modeltest3.json', '{}') A.quit(0) end
local function gearline(c)
    local out = {}
    for _, e in ipairs(c:equipment() or {}) do out[#out + 1] = e.slot .. ':' .. tostring(e.item.name or e.item.type) end
    return table.concat(out, ', ')
end
local function walk(comp, hx, hy, tag)
    local x, y = comp:position()
    local tx = x > hx and hx - 200 or hx + 200
    comp:order_move(tx, hy)
    gear.wait(0.7) A.screenshot(tag .. '-mid')
    gear.wait(2.8)
    local x2, y2 = comp:position()
    print(tag, 'moved', math.floor(math.abs(x2 - x) + math.abs(y2 - y)))
    A.screenshot(tag .. '-end')
end
gear.task(function()
    A.wait_for_menu(120)
    if not A.wait_for_game(180) then return finish() end
    gear.wait(3)
    local comp = gear.party.recruit('gladiator', {experience = 20000})
    gear.wait(2)
    gear.party.control(comp)
    gear.wait(2)
    local hx, hy = comp:position()
    print('gear', gearline(comp))
    local picks = {}
    for _, word in ipairs({'schwert', 'axt', 'bogen', 'sword', 'axe'}) do
        local t = gear.lookup.search('item', word, 3)
        for _, i in ipairs(t) do picks[#picks + 1] = i print('item', word, i.id, i.name) end
    end
    comp:set_model(39)
    gear.wait(1)
    walk(comp, hx, hy, 'armed0')
    for _, n in ipairs(gear.ui.texture_names()) do if n:find('SOLDIER') or n:find('SOLDAT') then print('tex', n) end end
    local n = 0
    for _, it in ipairs(picks) do
        if n >= 3 then break end
        if comp:equip_slot(it.id) then
            local obj = gear.world.spawn(it.id, hx + 20, hy + 20)
            if obj then n = n + 1 comp:pickup(obj) gear.wait(1) end
        end
    end
    print('gear', gearline(comp))
    local function fight(tag)
        local x, y = comp:position()
        local g = gear.world.spawn(118, x + 90, y + 30)
        gear.wait(0.5)
        comp:order_attack(g)
        for i = 1, 3 do gear.wait(0.8) A.screenshot(tag .. '-fight' .. i) end
        local a = (comp:abilities() or {})[1]
        if a and g and g:exists() then print(tag, 'art', a.id, comp:order_ability(a.id, g)) gear.wait(0.8) A.screenshot(tag .. '-art') end
        gear.wait(2)
        print(tag, 'goblin', g and g:exists() and (g.hp and g:hp() or '?') or 'gone')
        if g and g:exists() then g:remove() end
        comp:order_stop() gear.wait(2) A.screenshot(tag .. '-idle')
    end
    for _, id in ipairs({39, 257}) do
        comp:set_model(id)
        gear.wait(1)
        local skin = gear.ui.texture_image(id == 39 and 'OGRE_CLOTH.TGA' or 'SOLDIER.TGA')
        if skin then comp:set_texture(skin) end
        walk(comp, hx, hy, 'm' .. id)
        fight('m' .. id)
    end
    finish()
end)
