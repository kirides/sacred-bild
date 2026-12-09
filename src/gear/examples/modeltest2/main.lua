if not gear.auto then return end
local A = gear.auto
local function finish() A.write('modeltest2.json', '{}') A.quit(0) end
gear.task(function()
    A.wait_for_menu(120)
    if not A.wait_for_game(180) then return finish() end
    gear.wait(3)
    local comp = gear.party.recruit('gladiator', {experience = 20000})
    gear.wait(2)
    gear.party.control(comp)
    gear.wait(2)
    local x, y = comp:position()
    local o = gear.world.spawn(39, x + 3, y + 3)
    gear.wait(2)
    local g = gear.world.spawn(118, x - 3, y + 3)
    gear.wait(1)
    print('goblin set_model', g:set_model(39))
    gear.wait(2)
    A.screenshot('big-goblin-ogre')
    o:remove()
    for i, id in ipairs({39, 40, 73, 49}) do comp:set_model(id) gear.wait(1.5) A.screenshot('big-t' .. i) end
    finish()
end)
