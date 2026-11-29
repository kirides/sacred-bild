-- Two-instance experiment: how do health and damage travel in a LAN game? (docs: the plan for zones in multiplayer)
--   host:  Sacred.exe -gear-auto -gear-mods=mpzexp -gear-instance=host   (start first)
--   join:  Sacred.exe -gear-auto -gear-mods=mpzexp -gear-instance=join   (once the host is in game)
-- The host drives: it sends commands over gear.mp; the client executes them and prints. Everything is read from the logs ("MPZ ...").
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
  if role == 'host' then
    A.ui_click(px(820, 400))            -- the Dark Elf
  else
    A.ui_click(px(1270, 600))           -- the Daemon
  end
  gear.wait(2)
  A.screenshot('m1-heroes')
  A.ui_click(px(910, 838))              -- next
  gear.wait(3)
  A.screenshot('m2-games')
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
    for i = 1, 45 do                    -- the list fills as the host's announcement arrives
      gear.wait(3)
      A.ui_click(px(555, 75))           -- the first game
      gear.wait(1)
      A.ui_click(px(747, 448))          -- join (then the password dialog)
      gear.wait(2)
      if i == 3 then
        A.ui_click(px(600, 190))        -- the password field of the join dialog
        gear.wait(0.5)
        A.type('1234')                  -- NETWORK_PASSWORD of the remake server's Gameserver.cfg
        gear.wait(0.5)
      end
      if i >= 3 then A.ui_click(px(747, 448)) end   -- start
      gear.wait(3)
      A.screenshot('m3-join-' .. i)
      if A.wait_for_game(3) then return end
    end
  end
end

local function creature_dump(tag)
  local hero = gear.world.hero()
  local x, y = hero:position()
  say('%s hero id %s at %d,%d hp %s', tag, tostring(hero.id), x, y, tostring(hero:hp()))
  for _, p in ipairs(mp.players()) do
    local h = p:hero()
    say('%s player slot %s name %s hero id %s hp %s local %s', tag, tostring(p.slot), tostring(p.name), tostring(h and h.id), tostring(h and h:hp()), tostring(p.is_local))
  end
  for _, c in ipairs(gear.world.creatures_near(x, y, 2500, {limit = 80})) do
    if not c:is_hero() then
      local own = A.object_bytes(c.id, 0x39, 1)
      local cx, cy = c:position()
      say('%s creature %d type %s owner %s hp %s/%s at %d,%d', tag, c.id, tostring(c:type_name()), tostring(own), tostring(c:hp()), tostring(c:max_hp()), cx, cy)
    end
  end
end

local function watch(tag, id, secs)
  for i = 0, secs do
    local c = gear.world.object(id)
    say('%s watch %d t=%d hp %s', tag, id, i, tostring(c and c:hp()))
    gear.wait(1)
  end
end

local function u32(v) return string.format('%02x%02x%02x%02x', v % 256, math.floor(v / 256) % 256, math.floor(v / 65536) % 256, math.floor(v / 16777216) % 256) end

-- the commands the client runs for the host
local handlers = {}
function handlers.dump(a) creature_dump('c-dump') end
function handlers.watch(a) watch('c', a.id, a.secs) end
function handlers.hurt(a) say('hurt %d by %d -> %s', a.id, a.amount, gear.json.encode({A.hurt(a.id, a.amount)})) end
function handlers.send(a) say('send type %s hex %s -> %s', tostring(a.type), a.hex, gear.json.encode({A.net_send(a.type, a.hex)})) end
local function mouse_attack(id)
  local hero = gear.world.hero()
  local c = gear.world.object(id)
  local x, y = c:position()
  local hx, hy = hero:position()
  -- the camera is on the local hero: the creature is at the hero's pixel plus the isometric offset (X 0.4668 (dx - dy), Y 0.5208 (dx + dy))
  local dx, dy = x - hx, y - hy
  local px, py = 900, 612   -- seen in the screenshots: the goblin stands there for both cameras
  say('mouse attack: creature %d at world %d,%d hero %d,%d -> pixel %d,%d', id, x, y, hx, hy, px, py)
  A.key_down('control')
  gear.wait(0.1)
  A.click(px, py)
  gear.wait(0.1)
  A.key_up('control')
  return true
end
function handlers.attack(a) mouse_attack(a.id) end
function handlers.shot(a) A.screenshot(a.name) end

local inbox = {}
gear.on('mp_message', function(from, channel, payload)
  if channel == 'mpzexp' then inbox[#inbox + 1] = payload end
end)

local function run_commands()
  while true do
    gear.wait(0.2)
    while #inbox > 0 do
      local m = table.remove(inbox, 1)
      if m.cmd == 'done' then return end
      local h = handlers[m.cmd]
      if h then
        local ok, err = pcall(h, m)
        if not ok then say('error in %s: %s', m.cmd, tostring(err)) end
      end
    end
  end
end

gear.task(function()
  menus()
  if not A.wait_for_game(240) then say('no game') return A.quit(1) end
  gear.wait(5)
  say('in game: mode %s local slot %s host %s', tostring(mp.mode()), tostring(mp.local_slot()), tostring(mp.host_slot()))
  if role ~= 'host' then
    run_commands()
    return A.quit(0)
  end
  -- the host waits for the other player
  gear.wait_until(function() return #mp.players() >= 2 end, 240)
  gear.wait(8)
  say('players: %d', #mp.players())
  creature_dump('h-dump')
  local other
  for _, p in ipairs(mp.players()) do if not p.is_local then other = p end end
  if not other then say('no other player') return A.quit(1) end
  local function cmd(t) mp.send('mpzexp', t, other.slot) end
  cmd{cmd = 'dump'}
  gear.wait(4)
  local hero = gear.world.hero()
  local x, y = hero:position()
  local target
  for _, c in ipairs(gear.world.creatures_near(x, y, 2500, {limit = 80})) do
    if not c:is_hero() and (c:hp() or 0) > 30 then target = c break end
  end
  if not target then say('no target creature') return A.quit(1) end
  local X = target.id
  say('target creature %d (%s) hp %s', X, tostring(target:type_name()), tostring(target:hp()))

  -- E1: the host writes the health of a creature
  say('E1 host hurts %d by 5: %s', X, gear.json.encode({A.hurt(X, 5)}))
  cmd{cmd = 'watch', id = X, secs = 5}
  watch('E1', X, 5)
  -- E2: the client writes it
  cmd{cmd = 'hurt', id = X, amount = 5}
  cmd{cmd = 'watch', id = X, secs = 5}
  watch('E2', X, 5)
  -- E3: the client sends a damage message 0x17A (target, damage, resource, attacker, impact enabled, impact data)
  local cslot = other.slot
  cmd{cmd = 'send', type = 0x17A, hex = u32(X) .. u32(7) .. u32(0) .. u32(cslot) .. u32(0) .. u32(0)}
  cmd{cmd = 'watch', id = X, secs = 5}
  watch('E3', X, 5)
  -- E4: the host sends the same message itself
  say('E4 host sends 0x17A: %s', gear.json.encode({A.net_send(0x17A, u32(X) .. u32(7) .. u32(0) .. u32(hero.id) .. u32(0) .. u32(0))}))
  cmd{cmd = 'watch', id = X, secs = 5}
  watch('E4', X, 5)
  -- E5: the host sends absolute health 0x128 for the creature
  say('E5 host sends 0x128 hp 50: %s', gear.json.encode({A.net_send(0x128, u32(X) .. u32(50))}))
  cmd{cmd = 'watch', id = X, secs = 5}
  watch('E5', X, 5)
  -- E6: damage messages on heroes: the host hits the client's hero, then the client hits the host's hero
  local ch = other:hero()
  say('E6 host sends 0x17A at the client hero %d (hp %s)', ch.id, tostring(ch:hp()))
  A.net_send(0x17A, u32(ch.id) .. u32(9) .. u32(0) .. u32(hero.id) .. u32(0) .. u32(0))
  cmd{cmd = 'watch', id = ch.id, secs = 4}
  watch('E6', ch.id, 4)
  cmd{cmd = 'send', type = 0x17A, hex = u32(hero.id) .. u32(9) .. u32(0) .. u32(ch.id) .. u32(0) .. u32(0)}
  watch('E6b host hero', hero.id, 4)
  -- E7: a natural hit: the host's hero attacks the creature; E8: the client's hero does
  do
    A.screenshot('h-before-attack')
    mouse_attack(X)
    cmd{cmd = 'watch', id = X, secs = 14}
    watch('E7', X, 14)
    A.screenshot('h-after-attack')
    cmd{cmd = 'attack', id = X}
    cmd{cmd = 'watch', id = X, secs = 20}
    watch('E8', X, 20)
  end
  A.screenshot('h-end')
  cmd{cmd = 'shot', name = 'c-end'}
  gear.wait(2)
  cmd{cmd = 'done'}
  gear.wait(3)
  say('experiment finished')
  A.quit(0)
end)
