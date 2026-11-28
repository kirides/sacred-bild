-- Test of gear.pfx.emitter (Sacred.exe -gear-auto -gear-load=N -gear-mods=pfxemit): a fountain of the game's own glow sprite, a star atlas
-- from the mod's PNG, an alpha-blended ring. Screenshots go to GearAutomation\<instance>.
if not gear.auto then return end
local A = gear.auto
local res = {passed = 0, failed = 0}
local function check(n, ok, d)
    if ok then res.passed = res.passed + 1 else res.failed = res.failed + 1 end
    print((ok and 'PASS ' or 'FAIL ') .. n .. (d ~= nil and (': ' .. tostring(d)) or ''))
end

gear.task(function()
    A.wait_for_menu(120)
    if not A.wait_for_game(180) then A.quit(1) return end
    gear.wait(4)
    local h = gear.world.hero()
    local x, y = h:position()
    A.screenshot('before')

    check('define game texture', pcall(gear.pfx.emitter, {id = 1, texture = 'PARTICLE_GLOW01.TGA', duration = 3, rate = 60, life = {0.8, 1.4},
        size = {8, 14}, speed = {40, 90}, elevation = 80, spread = 25, gravity = 60, color_start = 0xFFC040, color_end = 0xFF2000, fade_in = 0.1, fade_out = 0.6}))
    check('define own png atlas', pcall(gear.pfx.emitter, {id = 2, file = 'star_atlas.png', atlas = 4, animate = true, duration = 2, rate = 14,
        life = 1.6, size = {16, 22}, speed = {10, 25}, elevation = 90, spread = 10, size_end = 1.6, color_start = 0x80D0FF, color_end = 0xFFFFFF,
        spin = 90, rotation = {0, 360}}))
    check('define own png ring alpha', pcall(gear.pfx.emitter, {id = 3, file = 'ring.png', additive = false, duration = 2, rate = 3, life = 1.5,
        size = {10, 10}, size_end = 6, speed = 0, spread = 0, color_start = 0x40FF40, color_end = 0x40FF40, alpha = 0.9, fade_in = 0.05, fade_out = 0.7}))

    local id, err = gear.pfx.emit(1, h, {height = 10})
    check('emit 1', id ~= nil, err)
    gear.wait(1.0)
    A.screenshot('fountain-1.0')
    id, err = gear.pfx.emit(2, x, y + 120, {height = 30, scale = 1})
    check('emit 2', id ~= nil, err)
    id, err = gear.pfx.emit(3, x - 150, y, {height = 2})
    check('emit 3', id ~= nil, err)
    gear.wait(0.8)
    A.screenshot('all-a')
    gear.wait(1.0)
    A.screenshot('all-b')
    print('PFX stats ' .. gear.json.encode(gear.pfx.stats()))
    gear.wait(5)
    A.screenshot('after')
    local st = gear.pfx.stats()
    check('emitters started', st.emitters_started >= 3, st.emitters_started)
    print(('PFX result %d passed %d failed'):format(res.passed, res.failed))
    A.write('pfxemit.json', gear.json.encode(res))
    A.quit(res.failed == 0 and 0 or 1)
end)
