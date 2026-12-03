-- An automation run of hits above 65534: the hero attacks tough test wolves and the health they lose is measured.
--   Sacred.exe -gear-auto -gear-load=N -gear-mods=damagecaptest
-- Any savegame with a hero in the open and a hostile creature somewhere near (the test wolves take its allegiance).
-- Writes "CHECK ok|FAIL ..." lines to the log and quits with 0 when all passed.
if not gear.auto then return end
local A = gear.auto
local MAX = 20000000

local failed, total = 0, 0
local function check(ok, what)
  total = total + 1
  if not ok then failed = failed + 1 end
  print('CHECK ' .. (ok and 'ok' or 'FAIL') .. ' ' .. what)
end

local target, want, seen
local hits, sum = 0, 0      -- hits on the target and the engine's own totals since the last measurement
gear.on('damage', function(hit)
  if not target or hit.victim ~= target.id then return end
  seen = hit.damage
  hits, sum = hits + 1, sum + hit.damage
  return want
end)

gear.task(function()
  A.wait_for_menu(120)
  A.wait_for_game(180)
  gear.wait(3)
  local hero = gear.world.hero()
  local x, y = hero:position()
  local wolf_type = gear.data.object_types:search('wolf', 5)[1].id
  local template
  for _, c in ipairs(gear.world.creatures_near(x, y, 4000, {limit = 300})) do
    if c.id ~= hero.id and hero:is_enemy(c) and not c:is_hero() then template = c break end
  end
  check(template ~= nil, 'a hostile creature to copy: ' .. tostring(template and template:type_name()))

  local function wolf(mods)
    local w = assert(gear.world.spawn(wolf_type, x + 70, y + 70, {like = template}))
    w:copy_stats(template)
    assert(w:set_modifiers(mods))
    gear.wait(1)
    return w
  end

  -- the health the target loses to the next hit that does something (nil: none within 40 s)
  local function next_drop()
    local before = target:hp()
    seen, hits, sum = nil, 0, 0
    for k = 1, 400 do
      if k % 50 == 1 then hero:order_attack(target) end
      gear.wait(0.1)
      local now = target:hp()
      if not now then return nil end
      -- more than a regeneration step down
      if seen and now < before then return before - now, hits, sum end
      before = now
    end
  end

  target = wolf({health = 100000, damage = 0})
  print(string.format('DC target max hp %d hp %d, hero level %s', target:max_hp(), target:hp(), tostring(hero:level())))

  -- handler answers: what comes off the health is the answer, up to MAX
  for _, v in ipairs({65534, 65535, 100000, 1500000, 5000000}) do
    want = v
    local drop, n = next_drop()
    check(drop and n > 0 and drop == n * v, string.format('hits of %d take %s (%s hits)', v, tostring(drop), tostring(n)))
  end
  A.screenshot('after-handler')

  -- the engine's own hit above 65535 (no answer from the handler): the hero's magic damage raised by a buff. Much larger raised
  -- values make the engine work out the test wolf's values anew (its health boost is put back), so they are not measured here.
  gear.buffs.apply(hero, {id = 'dcmagic', name = 'dcmagic', duration = 60, stats = {damage_min_magic = 60000, damage_max_magic = 60000}})
  gear.wait(1)
  target = wolf({health = 100000, damage = 0})
  want = nil
  local drop, n, engine
  for _ = 1, 4 do
    drop, n, engine = next_drop()
    print(string.format('DC natural: engine %s, health lost %s (%s hits)', tostring(engine), tostring(drop), tostring(n)))
    if engine and engine > 65535 then break end
  end
  check(drop and engine > 65535 and drop == engine, 'a hit of the game itself above 65535 takes all of it')
  gear.buffs.remove(hero, 'dcmagic')
  gear.wait(1)

  -- at and above the limit: the target dies, the game goes on
  for _, v in ipairs({MAX, 2147483647}) do
    target = wolf({health = 100000, damage = 0})
    local max = target:max_hp()
    want = v
    for k = 1, 400 do
      if target:is_dead() or target:hp() ~= max then break end
      if k % 50 == 1 then hero:order_attack(target) end
      gear.wait(0.1)
    end
    gear.wait(2)
    local left = target:hp()
    if max > MAX then
      check(left == max - MAX, string.format('a hit of %d takes %s of %d (limit %d)', v, tostring(left and max - left), max, MAX))
    else
      check(target:is_dead() or left == 0, string.format('a hit of %d kills %d health (left %s)', v, max, tostring(left)))
    end
    A.screenshot('limit-' .. v)
  end
  target = nil
  gear.wait(5)
  check(gear.world.hero() ~= nil and gear.world.hero():hp() > 0, 'the game runs on, hero hp ' .. tostring(gear.world.hero():hp()))

  print(string.format('CHECK done: %d of %d failed', failed, total))
  A.quit(failed == 0 and 0 or 1)
end)
