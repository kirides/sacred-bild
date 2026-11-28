-- The sentry part of the ground zone self test (required by main.lua after the zone checks): gear.zones.sentry.
return function(check, A, hero, x, y, template, wolf_type)
  -- emitters: a bolt of light over the target and a flash at the post
  gear.pfx.emitter({id = 2, texture = 'PARTICLE_GLOW01.TGA', duration = 0.5, rate = 0, burst = 14, life = 0.6, size = {10, 16}, speed = {20, 60},
    elevation = 90, spread = 90, color_start = 0xFFFFFF, color_end = 0x40A0FF, alpha = 1, max = 40})
  gear.pfx.emitter({id = 3, texture = 'PARTICLE_GLOW01.TGA', duration = 0.4, rate = 0, burst = 8, life = 0.5, size = {14, 20}, speed = {5, 15},
    elevation = 90, spread = 40, color_start = 0xFFE080, color_end = 0xFF6000, alpha = 1, max = 20})

  local function foe(dx, dy, hp_factor)
    local w = assert(gear.world.spawn(wolf_type, x + dx, y + dy, {like = template}))
    w:set_modifiers{health = hp_factor or 30, damage = 0}
    return w
  end

  -- a clean field: the wolves of the zone checks (and any other hostile creature near) are removed
  for _, c in ipairs(gear.world.creatures_near(x, y, 2500, {limit = 300})) do
    if c.id ~= template.id and not c:is_hero() and hero:is_enemy(c) then c:remove() end
  end
  gear.wait(0.5)

  -- validation
  local bad, why = gear.zones.sentry{x = x, y = y, range = 0}
  check(bad == nil and why ~= nil, 'a sentry without range is refused: ' .. tostring(why))
  check(not pcall(gear.zones.sentry, {range = 100}), 'a sentry without a place is an error')

  -- a sentry with a body of its own: a wolf that takes the hero's allegiance and stands
  local a, body = gear.zones.sentry{type = wolf_type, x = x - 150, y = y + 150, owner = hero, range = 500, interval = 1, damage = {20, 20},
    targets = 2, shot_emitter = 2, muzzle_emitter = 3}
  check(a ~= nil and body ~= nil, 'a sentry with a body is made ' .. tostring(body))
  check(not hero:is_enemy(body), 'the body is no enemy of the hero')
  check(#gear.zones.sentries() == 1, 'it is listed')

  -- nobody in range: no volley (nothing runs)
  local far = foe(1500, 1500)
  gear.wait(2)
  check(gear.zones.sentries()[1].volleys == 0, 'no volley while nobody is in range')

  -- two foes come in range: one volley hits both (targets = 2), then one volley a second
  local f1, f2, f3 = foe(60, -200), foe(100, -230), foe(140, -260)
  local h1, h2, h3 = f1:hp(), f2:hp(), f3:hp()
  gear.wait(3.2)
  A.screenshot('sentry')
  local s = gear.zones.sentries()[1]
  check(s.volleys >= 3 and s.volleys <= 5, 'a volley a second (' .. s.volleys .. ' volleys in 3.2 s)')
  check(s.hits == s.volleys * 2 or s.hits == s.volleys * 2 - 1, 'two targets a volley (' .. s.hits .. ' hits)')
  check(s.damage == s.hits * 20, 'the sentry counts its damage (' .. s.damage .. ')')
  local lost = (h1 - f1:hp()) + (h2 - f2:hp()) + (h3 - f3:hp())
  check(lost >= s.damage - 20, 'the foes lost that health (' .. lost .. ')')
  check(f1:hp() < h1 and f2:hp() < h2, 'the two nearest were picked (' .. f1:hp() .. ', ' .. f2:hp() .. ', ' .. f3:hp() .. ')')

  -- weakest pick: a foe with little health dies first
  gear.zones.cancel_sentry(a)
  check(#gear.zones.sentries() == 0, 'cancel removes a sentry')
  local b = gear.zones.sentry{x = x, y = y, owner = hero, range = 600, interval = 0.5, damage = 40, pick = 'weakest', duration = 6}
  check(b ~= nil, 'a bodiless sentry is made')
  local weak = foe(200, -100, 1)
  weak:set_hp(30)
  gear.wait(1.6)
  check(weak:hp() == 0, 'the weakest foe was picked and died (hp ' .. tostring(weak:hp()) .. ')')
  check(gear.zones.stats().kills >= 1, 'the kill is counted')

  -- the body dies: the sentry ends
  local c, body2 = gear.zones.sentry{type = wolf_type, x = x + 300, y = y + 300, owner = hero, range = 300, interval = 1, damage = 5}
  check(c ~= nil, 'another sentry with a body')
  body2:set_modifiers{health = 1}
  body2:set_hp(1)
  gear.zones.create{x = x + 300, y = y + 300, radius = 80, duration = 3, damage = 100, affects = 'allies', owner = hero}
  gear.wait(2)
  local alive = false
  for _, e in ipairs(gear.zones.sentries()) do if e.id == c then alive = true end end
  check(not alive, 'a sentry ends when its body dies')

  -- the time: a bodiless sentry with a duration ends
  gear.wait_until(function() return #gear.zones.sentries() == 0 end, 8)
  check(#gear.zones.sentries() == 0, 'a sentry ends after its duration')
end
