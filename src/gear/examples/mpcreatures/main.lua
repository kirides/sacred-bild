-- Two-instance test of gear.world creatures in a LAN game: every change is a packet (applied here, sent to the host, relayed to the others).
--   join:  Sacred.exe -gear-auto -gear-mods=mpcreatures -gear-instance=join   (start first, it waits in the LAN list)
--   host:  Sacred.exe -gear-auto -gear-mods=mpcreatures -gear-instance=host   (starts last, creates the game)
-- The host drives the checks over gear.mp; both computers print "MPC ..." lines, read them from the logs. The town's creatures (the horse, the
-- fishermen) are the targets: the zones here hurt `all`, so no hostile creature is needed.
if not gear.auto then return end
local A, mp = gear.auto, gear.mp
local role = A.instance
local function say(...) print('MPC ' .. role .. ' ' .. string.format(...)) end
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
  if channel == 'mpcreatures' then inbox[#inbox + 1] = payload end
end)


local function state(id)
  local c = gear.world.object(id)
  if not c then return 'id ' .. tostring(id) .. ' missing' end
  
  local o = c:info()
  local faction = c:allegiance()
  local x, y = c:position()
  local mods = c:modifiers()
  local own, here = c:owner(), c:owned_here()
  return ('id %d owner %s here %s type %s level %s hp %s/%s faction %s pos %d,%d mods %s'):format(id, tostring(own), tostring(here), tostring(c:type_name()), tostring(c:level()), tostring(c:hp()), tostring(c:max_hp()),
    tostring(faction), x or -1, y or -1, mods and gear.json.encode(mods) or 'none')
end

local handlers = {}
function handlers.report(m) say('report %s: %s', m.tag, state(m.id)) end
function handlers.spawn(m)
  local hero = gear.world.hero()
  local x, y = hero:position()
  local wolf = gear.data.object_types:search('wolf', 5)[1].id
  local c, err = gear.world.spawn(wolf, x + 150, y + 150)
  say('joiner spawn: %s %s', tostring(c and c.id), tostring(err))
  if c then
    say('joiner level %s', tostring(c:set_level(m.level)))
    say('joiner modifiers %s', tostring(c:set_modifiers{health = 2}))
    say('joiner hosts: host_slot %s', tostring(gear.mp.host_slot()))
    gear.mp.send('mpcreatures', {cmd = 'made', id = c.id}, 1)
  end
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
  do local r = A.mp_roster() for s, row in ipairs(r) do if row[1] ~= 0 or row[8] ~= 0 then say('roster %d: %s', s, table.concat(row, ' ')) end end end
  say('in game: mode %s slot %s host %s can_change %s', mp.mode(), tostring(mp.local_slot()), tostring(mp.host_slot()), tostring(gear.world.can_change()))
  if role ~= 'host' then
    run_commands()
    return A.quit(0)
  end
  gear.wait_until(function() return #mp.players() >= 2 end, 240)
  gear.wait(8)
  local other
  for _, p in ipairs(mp.players()) do if not p.is_local then other = p end end
  if not other then say('no other player') return A.quit(1) end
  local function cmd(t) mp.send('mpcreatures', t, other.slot) end
  local hero = gear.world.hero()
  local x, y = hero:position()
  local wolf = gear.data.object_types:search('wolf', 5)[1].id

  -- 1: the host makes a wolf and changes it: every change must reach the joiner's copy
  local c, err = gear.world.spawn(wolf, x + 150, y + 150)
  say('host spawn: %s %s', tostring(c and c.id), tostring(err))
  if not c then return A.quit(1) end
  gear.wait(2)
  say('host copy_allegiance %s', tostring(c:copy_allegiance(hero)))
  say('host set_level %s', tostring(c:set_level(20)))
  say('host set_pet %s', tostring(c:set_pet{scale = 1.5, untargetable = true}))
  say('host set_modifiers %s', tostring(c:set_modifiers{health = 3, damage = 2}))
  gear.wait(2)
  say('host state: %s', state(c.id))
  cmd{cmd = 'report', tag = 'host wolf', id = c.id}
  gear.wait(2)
  -- 2: an order from the owner's computer: the wolf walks, the joiner sees it move
  local ox, oy = c:position()
  say('host order_move %s', tostring(select(1, c:order_move(ox + 400, oy))))
  gear.wait(5)
  say('host state after move: %s', state(c.id))
  cmd{cmd = 'report', tag = 'after move', id = c.id}
  gear.wait(2)
  -- 3: the joiner makes a wolf: the host sees it with the joiner's level
  cmd{cmd = 'spawn', level = 11}
  gear.wait_until(function() return #inbox > 0 end, 20)
  local made = inbox[1]
  gear.wait(2)
  say('host sees the joiner wolf: %s', made and state(made.id) or 'nothing made')
  -- 4: remove: gone on both
  say('host remove %s', tostring(c:remove()))
  gear.wait(2)
  say('host after remove: %s', state(c.id))
  cmd{cmd = 'report', tag = 'after remove', id = c.id}
  gear.wait(3)
  cmd{cmd = 'done'}
  gear.wait(3)
  say('finished')
  A.quit(0)
end)
