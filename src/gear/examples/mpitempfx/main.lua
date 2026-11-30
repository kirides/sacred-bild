-- Two-instance test of gear.pfx.attach in a LAN game (packets: applied here, sent to the host, relayed; a late joiner gets a re-send).
--   join:  Sacred.exe -gear-auto -gear-mods=mpitempfx -gear-instance=join   (start first, it waits in the LAN list)
--   host:  Sacred.exe -gear-auto -gear-mods=mpitempfx -gear-instance=host   (starts last, creates the game)
-- Each computer attaches an aura to its own hero; both then look at the other's hero. Result lines: "MPFX <role> ...".
if not gear.auto then return end
local A = gear.auto
local role = A.instance
local function say(...) print('MPFX ' .. role .. ' ' .. string.format(...)) end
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


local MIST = 41
gear.pfx.emitter{id = MIST, texture = 'PARTICLE_GLOW01.TGA', rate = 30, life = {1.2, 2}, size = {14, 26}, size_end = 2, speed = {5, 15}, elevation = 60,
    spread = 90, radius = 60, height = 10, color_start = role == 'host' and 0x40C020 or 0xC04020, color_end = 0x102008, alpha = 0.5}

local function count(c, key)
    local n = 0
    for _, a in ipairs(gear.pfx.attached(c)) do if a.key == key then n = n + 1 end end
    return n
end

gear.task(function()
    menus()
    if not A.wait_for_game(120) then say('no game') A.quit(1) return end
    local mine = gear.world.hero()
    -- the host attaches at once, before the joiner is in (the re-send when the joiner's handshake finishes must show it to them); the joiner
    -- attaches when it sees two players (the packet path)
    if role == 'host' then
        local ok, err = gear.pfx.attach(mine, MIST, {key = 'mpfx:aura', height = 20})
        say('attach own hero at once: %s %s', tostring(ok), tostring(err))
    end
    local waited = 0
    while #gear.mp.players() < 2 and waited < 150 do gear.wait(2) waited = waited + 2 end
    say('players now %d after %d s', #gear.mp.players(), waited)
    if role ~= 'host' then
        gear.wait(3)
        local ok, err = gear.pfx.attach(mine, MIST, {key = 'mpfx:aura', height = 20})
        say('attach own hero: %s %s', tostring(ok), tostring(err))
    end
    gear.wait(12)
    local others = 0
    for _, p in ipairs(gear.mp.players()) do
        if not p.is_local then
            local c = gear.world.object(p.slot)
            say('other hero slot %d has the aura: %d', p.slot, c and count(c, 'mpfx:aura') or -1)
            others = others + 1
        end
    end
    say('own hero aura: %d; others looked at: %d', count(mine, 'mpfx:aura'), others)
    A.screenshot('mp-' .. role)
    if role == 'host' then
        gear.wait(30)       -- the joiner looks in this time
        gear.pfx.detach(mine, 'mpfx:aura')
        gear.wait(10)
    else
        gear.wait(36)       -- the host detaches its aura meanwhile
    end
    for _, p in ipairs(gear.mp.players()) do
        if not p.is_local then
            local c = gear.world.object(p.slot)
            say('after the host detached: other hero slot %d aura: %d (the joiner keeps its own: %d)', p.slot, c and count(c, 'mpfx:aura') or -1, count(mine, 'mpfx:aura'))
        end
    end
    gear.wait(3)
    A.quit(0)
end)
