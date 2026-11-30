-- Test of gear.pfx.item_effect (Sacred.exe -gear-auto -gear-load=N -gear-mods=itemfx): an emitter at the bone of an item's model. The hero's wielded weapon and a
-- hammer of the mod's own lying on the ground get one; screenshots go to GearAutomation\<instance>.
if not gear.auto then return end
local A, W = gear.auto, gear.world
local res = {passed = 0, failed = 0}
local function check(n, ok, d)
    if ok then res.passed = res.passed + 1 else res.failed = res.failed + 1 end
    print((ok and 'PASS ' or 'FAIL ') .. n .. (d ~= nil and (': ' .. tostring(d)) or ''))
end
local K = W.ENUMS.item_kind
local THUNDER = 33
gear.pfx.emitter{id = THUNDER, texture = 'PARTICLE_GLOW01.TGA', rate = 60, life = {0.15, 0.4}, size = {3, 8}, speed = {20, 60}, spread = 180, radius = 4,
    color_start = 0xE0F0FF, color_end = 0x3050FF, alpha = 1, fade_in = 0.05, fade_out = 0.5}

gear.task(function()
    A.wait_for_menu(120)
    if not A.wait_for_game(180) then A.quit(1) return end
    gear.wait(3)
    local hero = W.hero()
    local wtype
    for _, e in ipairs(hero:equipment() or {}) do if e.slot == W.ENUMS.equipment_slot.WEAPON then wtype = e.item.type end end
    check('hero has a weapon', wtype ~= nil, tostring(wtype))
    check('bad bone name type refused', not pcall(gear.pfx.item_effect, {id = 'x', item = wtype, emitter = THUNDER, bone = 5}))
    gear.pfx.item_effect_debug(true)
    check('define', gear.pfx.item_effect{id = 'hero_weapon', item = wtype, emitter = THUNDER, bone = 'weapon_fx01'})
    gear.wait(2)
    A.screenshot('weapon-fx01')
    local st = gear.pfx.item_effect_stats()
    print('ITEMFX stats ' .. gear.json.encode(st))
    check('the weapon was drawn and placed', st.placed > 0, gear.json.encode(st))
    check('an emitter was made', st.created > 0, gear.json.encode(st))
    for _, bone in ipairs({'weapon_fx02', 'weapon_fx03', 'weapon_gl01', 'weapon_gm01'}) do
        gear.pfx.remove_item_effect('hero_weapon')
        gear.pfx.item_effect{id = 'hero_weapon', item = wtype, emitter = THUNDER, bone = bone}
        gear.wait(1.5)
        local s = gear.pfx.item_effect_stats()
        print('ITEMFX bone ' .. bone .. ' ' .. gear.json.encode(s))
        A.screenshot('bone-' .. bone)
    end
    gear.pfx.remove_item_effect('hero_weapon')
    -- a hammer of the mod's own (a copy of the dwarf warhammer) in the hands of a gladiator
    local base = 1711
    check('define_type 6160', gear.inv.define_type(6160, base, 0))
    local hx, hy = hero:position()
    local glad = assert(W.spawn(2, hx + 120, hy + 40))
    local hammer = assert(W.spawn(6160, hx + 100, hy + 60))
    check('the gladiator carries the hammer', glad:carry(W.ENUMS.equipment_slot.WEAPON, hammer))
    gear.wait(1.5)
    A.screenshot('hammer-none')
    -- the bone's own axes: a dot of its own colour 60 units out along each axis (+ and -)
    local colors = {0xFF3030, 0x30FF30, 0x3030FF}
    local axes = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}
    for a = 1, 3 do
        gear.pfx.emitter{id = 40 + a, texture = 'PARTICLE_GLOW01.TGA', rate = 30, life = 0.3, size = 5, speed = 0, color_start = colors[a], color_end = colors[a]}
        gear.pfx.emitter{id = 50 + a, texture = 'PARTICLE_GLOW01.TGA', rate = 30, life = 0.3, size = 3, speed = 0, color_start = 0xFFFFFF, color_end = colors[a]}
        local v = axes[a]
        gear.pfx.item_effect{id = 'plus' .. a, item = 6160, emitter = 40 + a, offset = {x = v[1] * 60, y = v[2] * 60, z = v[3] * 60}}
        gear.pfx.item_effect{id = 'minus' .. a, item = 6160, emitter = 50 + a, offset = {x = -v[1] * 60, y = -v[2] * 60, z = -v[3] * 60}}
    end
    gear.pfx.item_effect{id = 'root', item = 6160, emitter = THUNDER}
    gear.wait(1.5)
    A.screenshot('axes-1')
    glad:order_move(hx + 100, hy + 160)
    gear.wait(1.2)
    A.screenshot('axes-2')
    print(('PASSED %d FAILED %d'):format(res.passed, res.failed))
    A.write('itemfx.json', gear.json.encode(res))
    A.quit(res.failed == 0 and 0 or 1)
end)
