-- Self test of gear.sets (Sacred.exe -gear-auto -gear-load=1 -gear-instance=sets -gear-mods=settest): three item types of our own
-- (gear.inv.define_type on a helmet, an amulet and a ring) form a set; a wolf carries one, two, then three pieces and the set's
-- bonuses must come and stay (2 pieces: +40 poison damage, 3 pieces: also +60 poison resistance and 1.5 x armour).
if not gear.auto then return end
local A, W, B, S = gear.auto, gear.world, gear.buffs, gear.sets
local res = {passed = 0, failed = 0}
local function check(n, ok, d) if ok then res.passed = res.passed + 1 else res.failed = res.failed + 1 end print((ok and 'PASS ' or 'FAIL ') .. n .. (d ~= nil and (': ' .. tostring(d)) or '')) end
local RF, RM, AF = B.STATS.damage_max_poison, B.STATS.resist_poison, B.FACTORS.armor_factor   -- values the base items do not touch
local K = W.ENUMS.item_kind
local stats_events = {}
gear.on('creature.stats', function(e) stats_events[e.id] = (stats_events[e.id] or 0) + 1 end)

local function base_of(word, kind)
  for _, r in ipairs(gear.data.object_types:search(word, 60)) do
    if r.kind == kind then return r.id end
  end
end

gear.task(function()
  A.wait_for_menu(120)
  A.wait_for_game(180)
  gear.wait(2)
  local bases = {base_of('HELM', K.HELMET), base_of('AMULET', K.AMULET), base_of('RING', K.RING)}
  check('three bases found', bases[1] and bases[2] and bases[3], table.concat({tostring(bases[1]), tostring(bases[2]), tostring(bases[3])}, ' '))
  local slots = {W.ENUMS.equipment_slot.HEAD, W.ENUMS.equipment_slot.AMULET_1, W.ENUMS.equipment_slot.RING_1}
  for i = 1, 3 do check('define_type ' .. (6149 + i), gear.inv.define_type(6149 + i, bases[i], 0)) end
  local set = S.define{id = 'ember', name = 'Ember Regalia', pieces = {{type = 6150, name = 'Ember Helm'}, {type = 6151, name = 'Ember Amulet'}, {type = 6152, name = 'Ember Ring'}},
    bonuses = {[2] = {stats = {damage_max_poison = 40}}, [3] = {stats = {resist_poison = 60}, factors = {armor_factor = 1.5}, text = 'Embers of the dead'}}}
  check('set defined', S.of(6151) == set and #S.definitions() >= 1 and #set.tiers == 2)
  check('generated line', set.tiers[1].lines[1] == '+40 damage max poison', set.tiers[1].lines[1])
  local hx, hy = W.hero():position()
  local wolf = assert(W.spawn('WOLF.GRN', hx + 60, hy + 60))
  local f0 = B.fields(wolf)
  local function wear(i)
    local it = assert(W.spawn(6149 + i, hx + 60, hy + 70))
    check('carry piece ' .. i, wolf:carry(slots[i], it))
    gear.wait(1.2)
  end
  wear(1)
  check('one piece counted', (S.count(wolf, 'ember')) == 1, (S.count(wolf, 'ember')))
  local f1 = B.fields(wolf)
  check('no bonus with one piece', math.abs(f1[RF] - f0[RF]) < 0.01, f1[RF] - f0[RF])
  wear(2)
  local f2 = B.fields(wolf)
  check('two pieces: +40 damage', math.abs(f2[RF] - f0[RF] - 40) < 1, f2[RF] - f0[RF])
  check('two pieces: no +60 resistance yet (the items give a few points themselves)', math.abs(f2[RM] - f0[RM]) < 20, f2[RM] - f0[RM])
  wear(3)
  local f3 = B.fields(wolf)
  check('three pieces: damage stays', math.abs(f3[RF] - f2[RF]) < 1, f3[RF] - f0[RF])
  check('three pieces: +60 resistance', math.abs(f3[RM] - f2[RM] - 60) < 1, f3[RM] - f0[RM])
  check('three pieces: armour x1.5', math.abs(f3[AF] - f0[AF] * 1.5) < 0.01, f0[AF] .. ' -> ' .. f3[AF])
  -- no feedback: once the three tiers are in, the creature's values stop being worked out anew (a set buff -> recalc -> look at it again must end)
  gear.wait(1)
  local n1 = stats_events[wolf.id] or 0
  gear.wait(2)
  local n2 = stats_events[wolf.id] or 0
  check('no feedback loop: no recalc events once settled', n2 == n1, n2 - n1 .. ' more in 2 s')
  check('few recalcs in total for 3 equips', n1 <= 20, n1)
  -- a hostile rule that strips the set buff on every recalc: the guard must stop the ping-pong and the game must stay up
  local before = stats_events[wolf.id] or 0
  local h = gear.on('creature.stats', function(e) if e.id == wolf.id then B.remove(wolf, 'sets:ember:2') end end)
  B.remove(wolf, 'sets:ember:2')   -- starts it: the set puts the buff back, the rule takes it away ...
  gear.wait(3)
  local flips = (stats_events[wolf.id] or 0) - before
  check('ping-pong with a hostile rule is cut off', flips > 0 and flips < 150, flips .. ' recalcs in 3 s')
  gear.off(h)
  gear.wait(6)   -- the guard's quiet time is over
  S.refresh(wolf)
  gear.wait(1)
  check('set bonus is back once the rule is gone', math.abs(B.fields(wolf)[RF] - f0[RF] - 40) < 1, B.fields(wolf)[RF] - f0[RF])
  local act = S.active(wolf)
  check('active lists the set', #act == 1 and act[1].count == 3, #act)
  -- The panel beside the item tooltip: the three pieces in the backpack, the cursor sweeps the open inventory until the game
  -- shows the tooltip of one of them (screenshot 'settest-tooltip': a panel with the set, three grey pieces and the bonuses).
  local pack = gear.inv.container('backpack')
  for i = 1, 3 do
    local it = W.spawn(6149 + i, hx, hy)
    local col, row = pack:free_spot(1, 1)
    if it and col then pack:put(it.id, col, row) end
  end
  A.show_window('UI_WND_INVENTORY', true)
  gear.wait(1)
  local win = gear.ui.window('UI_WND_INVENTORY')
  local found
  if win and win.bounds then
    local b = win.bounds
    for y = b.y + 10, b.y + b.h - 10, 14 do
      for x = b.x + 10, b.x + b.w - 10, 14 do
        local px, py = A.ui_to_pixels(x, y)
        A.move(px, py)
        gear.wait(0.05)
        local it = gear.ui.hovered_item()
        if it and it.type >= 6150 and it.type <= 6152 then found = it break end
      end
      if found then break end
    end
  end
  check('the cursor found a piece of the set in the inventory', found ~= nil)
  gear.wait(0.5)
  A.screenshot('settest-tooltip')
  print(('PASSED %d FAILED %d'):format(res.passed, res.failed))
  A.quit(res.failed == 0 and 0 or 1)
end)
