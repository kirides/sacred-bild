if not gear.auto then return end
local A = gear.auto
gear.task(function()
    A.wait_for_menu(120)
    if not A.wait_for_game(180) then A.quit(1) return end
    gear.wait(4)
    local h = gear.world.hero()
    if not h:ability(6) then h:learn(6, 5) end
    gear.wait(5)
    local x, y = h:position()
    print(('POS hero %d %d'):format(x, y))
    h:order_ability(6, x + 250, y)
    gear.wait(3)
    A.quit(0)
end)
