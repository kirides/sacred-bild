if not gear.auto then return end
local A = gear.auto
gear.task(function()
    A.wait_for_menu(120)
    if not A.wait_for_game(180) then A.quit(0) return end
    print('names fn', type(gear.ui.texture_names), gear.ui.texture_names and #gear.ui.texture_names())
    A.write('modeltest2.json', '{}') A.quit(0)
end)
