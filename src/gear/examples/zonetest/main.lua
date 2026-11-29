-- An automation run of the ground zones (gear.zones).
--   Sacred.exe -gear-auto -gear-load=N -gear-mods=zonetest
-- Any savegame with a hero in the open and a hostile creature somewhere on the map (the test wolves take its allegiance). Writes
-- "CHECK ok|FAIL ..." lines to the log and quits with 0 when all passed.
if not gear.auto then return end
local A = gear.auto

local failed, total = 0, 0
local function check(ok, what)
  total = total + 1
  if not ok then failed = failed + 1 end
  print('CHECK ' .. (ok and 'ok' or 'FAIL') .. ' ' .. what)
end

local DURATION = 9

gear.task(function()
  A.wait_for_menu(120)
  A.wait_for_game(180)
  gear.wait(3)
  local hero = gear.world.hero()
  local x, y = hero:position()
  local wolf_type = gear.data.object_types:search('wolf', 5)[1].id

  -- an emitter of the zone: orange glow sprites over the ground, as long as the zone
  gear.pfx.emitter({id = 1, texture = 'PARTICLE_GLOW01.TGA', duration = DURATION, rate = 40, life = 1.2, size = {12, 20}, speed = {5, 20},
    elevation = 90, spread = 60, radius = 140, height = 4, color_start = 0xFF8020, color_end = 0xC01000, alpha = 0.8, max = 200})

  -- a spawned creature has the faction of its type (the wolf is neutral); a hostile one of the map gives its allegiance to the test wolves
  local template
  for _, c in ipairs(gear.world.creatures_near(x, y, 4000, {limit = 300})) do
    if c.id ~= hero.id and hero:is_enemy(c) and not c:is_hero() then template = c break end
  end
  check(template ~= nil, 'a hostile creature to copy: ' .. tostring(template and template:type_name()))
  local function wolf_at(dx, dy, mods)
    local w = assert(gear.world.spawn(wolf_type, x + dx, y + dy, {like = template}))
    w:set_modifiers(mods or {damage = 0})
    return w
  end

  -- validation
  local bad, why = gear.zones.create{x = x, y = y, radius = -5}
  check(bad == nil and why ~= nil, 'a bad radius is refused: ' .. tostring(why))
  check(not pcall(gear.zones.create, {radius = 50}), 'a zone without a place is an error')

  -- A: a big wolf inside takes a tick every second, the zone counts what it took
  local big = wolf_at(70, 70, {health = 50, damage = 0})
  gear.wait(1)
  local hp0 = big:hp()
  A.screenshot('before')
  local id, err = gear.zones.create{x = x + 50, y = y + 50, radius = 450, duration = DURATION, interval = 1, damage = {14, 14},
    owner = hero, emitter = 1, emitter_height = 4}
  check(id ~= nil, 'a zone is created ' .. tostring(err))
  check(#gear.zones.list() == 1, 'it is listed')
  local t0 = gear.time()
  for k = 1, 7 do
    gear.wait(0.5)
    local zz = gear.zones.list()[1]
    local bx, by = big:position()
    print(string.format('ZT t=%.1f ticks=%s wolf at %s,%s zone at %d,%d hp %s', k * 0.5, tostring(zz and zz.ticks), tostring(bx), tostring(by), x + 50, y + 50, tostring(big:hp())))
  end
  A.screenshot('zone-3s')
  local z = gear.zones.list()[1]
  check(z and z.ticks >= 3 and z.ticks <= 5, 'one tick a second (' .. tostring(z and z.ticks) .. ' ticks in 3.5 s)')
  check(z and z.damage == z.ticks * 14, 'the zone counts its damage (' .. tostring(z and z.damage) .. ')')
  check(big:hp() <= hp0 - (z and z.damage or 0), 'the wolf lost at least that (' .. hp0 .. ' -> ' .. tostring(big:hp()) .. ')')

  -- B: a weak wolf made inside dies by the zone, through the engine's death (corpse, no more health)
  local weak = wolf_at(60, 60)
  weak:set_hp(5)
  gear.wait(1.5)
  A.screenshot('weak-dead')
  check(weak:hp() == 0, 'a wolf with 5 health died in the zone (hp ' .. tostring(weak:hp()) .. ')')
  local st = gear.zones.stats()
  check(st.kills >= 1, 'the zone counted the kill (' .. st.kills .. ' kills, ' .. st.ticks .. ' ticks)')
  print('creature updates seen ' .. tostring(st.updates))

  -- C: a creature that comes into the circle later is hit at once; one that leaves is not hit
  local walker = wolf_at(600, 600)
  local ticks0 = gear.zones.list()[1].ticks
  walker:teleport(x + 50, y + 50)
  gear.wait(0.6)
  check(gear.zones.list()[1].ticks > ticks0, 'a creature that enters is hit')
  walker:teleport(x + 600, y + 600)
  gear.wait(0.3)
  local ticks1 = gear.zones.list()[1].ticks
  gear.wait(2)
  local after = gear.zones.list()[1]
  check(after.ticks - ticks1 <= 6, 'outside the circle only the wolf inside is hit (' .. (after.ticks - ticks1) .. ' ticks in 2 s)')

  -- D: the zone ends after its time (the next creature update notices)
  gear.wait_until(function() return #gear.zones.list() == 0 end, DURATION + 3)
  check(#gear.zones.list() == 0, 'the zone ended after ' .. string.format('%.1f', gear.time() - t0) .. ' s')
  local ticks_end = gear.zones.stats().ticks
  gear.wait(2)
  check(gear.zones.stats().ticks == ticks_end, 'no zone tick after the end')

  -- E: cancel; an all zone may hurt the hero but never kill
  local cid = gear.zones.create{x = x, y = y, radius = 100, duration = 30, damage = 1}
  check(cid ~= nil and gear.zones.cancel(cid) and #gear.zones.list() == 0, 'cancel removes a zone')
  local hero_hp = hero:hp()
  local extra = wolf_at(20, 20)
  local all_id = gear.zones.create{x = x, y = y, radius = 200, duration = 4, damage = 5, affects = 'all', owner = hero}
  gear.wait(3)
  local all = gear.zones.list()[1]
  check(all and all.ticks > 0, 'an all zone hurts creatures of both sides (' .. tostring(all and all.ticks) .. ' ticks)')
  gear.wait(2)
  check(hero:hp() > 0, 'an all zone may hurt the hero but never kill (' .. hero_hp .. ' -> ' .. tostring(hero:hp()) .. ')')

  local ok, err = pcall(require('sentry'), check, A, hero, x, y, template, wolf_type)
  check(ok, 'the sentry checks ran' .. (ok and '' or ': ' .. tostring(err)))

  print(string.format('zonetest: %d checks, %d failed', total, failed))
  A.quit(failed == 0 and 0 or 1)
end)
