-- Two-instance test of gear.zones in a LAN game: every change is a packet (applied here, sent to the host, relayed to the others).
--   join:  Sacred.exe -gear-auto -gear-mods=mpzones -gear-instance=join   (start first, it waits in the LAN list)
--   host:  Sacred.exe -gear-auto -gear-mods=mpzones -gear-instance=host   (starts last, creates the game)
-- The host drives the checks over gear.mp; both computers print "MPZ ..." lines, read them from the logs. The town's creatures (the horse, the
-- fishermen) are the targets: the zones here hurt `all`, so no hostile creature is needed.
if not gear.auto then return end
local A, mp = gear.auto, gear.mp
local role = A.instance
local function say(...) print('MPZ ' .. role .. ' ' .. string.format(...)) end
local function px(x, y) return (x - 200) / 1.1719, y / 1.1719 end

local function menus()
  A.wait_for_menu(120)
  gear.wait(8)
  A.ui_click(512, 352)                  -- Multiplayer
  gear.wait(2)
  A.ui_click(512, 352 - 38 / 1.1719)    -- LAN
  gear.wait(3)
  if role == 'host' then A.ui_click(px(820, 400)) else A.ui_click(px(1270, 600)) end   -- the Dark Elf / the Daemon
  gear.wait(2)
  A.ui_click(px(910, 838))              -- next
  gear.wait(3)
  if role == 'host' then
    A.ui_click(px(553, 448))            -- create
    gear.wait(3)
    A.ui_click(px(747, 448))
    for _ = 1, 8 do
      gear.wait(5)
      if A.wait_for_game(1) then return end
      A.ui_click(px(747, 448))
      if A.wait_for_game(10) then return end
    end
  else
    for _ = 1, 45 do                    -- the list fills as the host's announcement arrives
      gear.wait(3)
      A.ui_click(px(555, 75))           -- the first game
      gear.wait(1)
      A.ui_click(px(747, 448))          -- join
      gear.wait(4)
      if A.wait_for_game(3) then return end
    end
  end
end

local inbox = {}
gear.on('mp_message', function(from, channel, payload)
  if channel == 'mpzones' then inbox[#inbox + 1] = payload end
end)

local function all_hp()
  local hero = gear.world.hero()
  local x, y = hero:position()
  local out = {'hero1=' .. tostring(gear.world.object(1) and gear.world.object(1):hp()), 'hero2=' .. tostring(gear.world.object(2) and gear.world.object(2):hp())}
  for _, c in ipairs(gear.world.creatures_near(x, y, 1200, {limit = 40})) do
    out[#out + 1] = c.id .. '=' .. tostring(c:hp())
  end
  table.sort(out)
  return table.concat(out, ' ')
end

local function hp_of(id)
  local c = gear.world.object(id)
  return c and c:hp()
end

gear.pfx.emitter({id = 1, texture = 'PARTICLE_GLOW01.TGA', duration = 1, rate = 20, life = 1, size = {10, 14}, speed = {10, 20}, color_start = 0xFFFFFF})

local handlers = {}
function handlers.body(m)
  local hero = gear.world.hero()
  local wolf = gear.data.object_types:search('wolf', 5)[1].id
  local id, body = gear.zones.sentry{at = hero, owner = hero, type = wolf, range = 700, duration = 8, interval = 1, damage = 5, affects = 'all'}
  say('body sentry %s body %s', tostring(id), tostring(body and body.id or body))
end
function handlers.report(m)
  local z, s = gear.zones.list(), gear.zones.sentries()
  say('report %s: zones %d sentries %d, stats %s', m.tag, #z, #s, gear.json.encode(gear.zones.stats()))
  say('hps %s: %s', m.tag, all_hp())
  say('emitters started %s', tostring(gear.pfx.stats().emitters_started))
  for _, e in ipairs(z) do say('  zone %d owner %d at %d,%d ticks %d', e.id, e.owner, e.x, e.y, e.ticks) end
  for _, e in ipairs(s) do say('  sentry %d owner %d volleys %d hits %d', e.id, e.owner, e.volleys, e.hits) end
end
function handlers.sentry(m)
  local hero = gear.world.hero()
  local id, err = gear.zones.sentry{at = hero, owner = hero, range = 700, duration = 8, interval = 1, damage = 5, affects = 'all'}
  say('sentry created %s %s', tostring(id), tostring(err))
end
function handlers.zone(m)
  local hero = gear.world.hero()
  local id, err = gear.zones.create{at = hero, owner = hero, radius = 900, duration = 8, interval = 1, damage = 7, affects = 'all'}
  say('zone created %s %s', tostring(id), tostring(err))
end

local function run_commands()
  while true do
    gear.wait(0.2)
    while #inbox > 0 do
      local m = table.remove(inbox, 1)
      if m.cmd == 'done' then return end
      local h = handlers[m.cmd]
      if h then local ok, err = pcall(h, m) if not ok then say('error in %s: %s', m.cmd, tostring(err)) end end
    end
  end
end

gear.task(function()
  menus()
  if not A.wait_for_game(240) then say('no game') return A.quit(1) end
  gear.wait(5)
  say('in game: mode %s slot %s host %s', mp.mode(), tostring(mp.local_slot()), tostring(mp.host_slot()))
  if role ~= 'host' then
    run_commands()
    return A.quit(0)
  end
  gear.wait_until(function() return #mp.players() >= 2 end, 240)
  gear.wait(8)
  local other
  for _, p in ipairs(mp.players()) do if not p.is_local then other = p end end
  if not other then say('no other player') return A.quit(1) end
  local function cmd(t) mp.send('mpzones', t, other.slot) end
  local hero = gear.world.hero()
  local x, y = hero:position()
  local target
  for _, c in ipairs(gear.world.creatures_near(x, y, 800, {limit = 40})) do
    if not c:is_hero() and (c:hp() or 0) >= 70 then target = c break end
  end
  if not target then say('no target') return A.quit(1) end
  local X = target.id
  say('target %d %s hp %s', X, tostring(target:type_name()), tostring(target:hp()))
  say('hps before: %s', all_hp())
  cmd{cmd = 'report', tag = 'before', id = X}
  gear.wait(2)

  -- 1: the host makes a zone over the town: the packet reaches the joiner, whose computer keeps it without finding creatures; the host's hits come back as packets
  local zid, err = gear.zones.create{at = hero, owner = hero, radius = 900, duration = 8, interval = 1, damage = 9, affects = 'all'}
  say('host zone %s %s', tostring(zid), tostring(err))
  gear.wait(4)
  say('hps zone-4s: %s', all_hp())
  cmd{cmd = 'report', tag = 'zone-4s', id = X}
  gear.wait(6)
  say('hps zone-end: %s (zones now %d)', all_hp(), #gear.zones.list())
  cmd{cmd = 'report', tag = 'zone-end', id = X}
  gear.wait(2)

  -- 2: the joiner makes a sentry: its hits go to the host and are applied there too
  cmd{cmd = 'sentry'}
  gear.wait(5)
  say('hps sentry-5s: %s (sentries on the host %d)', all_hp(), #gear.zones.sentries())
  cmd{cmd = 'report', tag = 'sentry-5s', id = X}
  gear.wait(5)
  cmd{cmd = 'report', tag = 'end', id = X}
  gear.wait(3)
  -- 3: the joiner makes a sentry with a body: the body is announced by the engine, the packets set it up here
  cmd{cmd = 'body'}
  gear.wait(4)
  say('hps body: %s (sentries on the host %d)', all_hp(), #gear.zones.sentries())
  local e0 = gear.pfx.stats().emitters_started
  cmd{cmd = 'report', tag = 'before-emit', id = X}
  gear.wait(1)
  -- 4: the host starts an emitter by packet: the joiner starts it too
  say('host emit: %s', gear.json.encode({gear.zones.emit(1, hero, {height = 20})}))
  gear.wait(1)
  say('host emitters started +%d', gear.pfx.stats().emitters_started - e0)
  cmd{cmd = 'report', tag = 'after-emit', id = X}
  gear.wait(10)
  cmd{cmd = 'report', tag = 'body-end', id = X}
  gear.wait(3)
  cmd{cmd = 'done'}
  gear.wait(3)
  say('finished')
  A.quit(0)
end)
