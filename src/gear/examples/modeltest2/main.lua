-- Shows heroes with big creature bodies (troll, ogre, orc ...) and with set_pet scale:
--   Sacred.exe -gear-auto -gear-load=N -gear-mods=modeltest2 -gear-instance=NAME
if not gear.auto then return end
local A = gear.auto
local party = gear.party
local function finish() A.write('modeltest2.json', '{}') A.quit(0) end

gear.task(function()
    A.wait_for_menu(120)
    if not A.wait_for_game(180) then return finish() end
    gear.wait(3)
    local comp = party.recruit('gladiator', {experience = 20000})
    if not comp then return finish() end
    gear.wait(2)
    party.control(comp)
    gear.wait(2)
    local seen, picks = {}, {}
    for _, word in ipairs({'troll', 'ogre', 'orc', 'zyklop', 'cyclops', 'golem', 'giant', 'riese', 'minotaur'}) do
        for _, t in ipairs(gear.lookup.search('creature_type', word, 8)) do
            print(('candidate %s: %d %s (%s)'):format(word, t.id, t.name, t.internal))
            local key = (t.internal or ''):lower()
            if not seen[key] then seen[key] = true; picks[#picks + 1] = t end
        end
    end
    local n = 0
    for _, t in ipairs(picks) do
        if n >= 8 then break end
        local ok, err = comp:set_model(t.id)
        if ok then
            n = n + 1
            gear.wait(1.2)
            print(('shot %d: %d %s (%s)'):format(n, t.id, t.name, t.internal))
            A.screenshot(('big-%d'):format(n))
            comp:order_move(comp:position() + 0, select(2, comp:position()))
        else
            print('set_model failed for ' .. tostring(t.internal) .. ': ' .. tostring(err))
        end
    end
    -- the scale of the first big body that worked
    comp:set_pet({scale = 0.8}) gear.wait(1.2) A.screenshot('big-scale-08')
    comp:set_pet({scale = 1.0}) gear.wait(0.5)
    finish()
end)
