-- Self test of gear.sets on the real hero (Sacred.exe -gear-auto -gear-load=1 -gear-instance=setreal -gear-mods=setrealtest): the set is the
-- hero's own main weapon (slot 12) and off-hand item (slot 13). The bonus must be there when both are worn (once, never stacked), go when
-- the hero changes weapon slot, come back with them, and be right after saving and reloading the game in either state.
if not gear.auto then return end
local A, W, B, S, G = gear.auto, gear.world, gear.buffs, gear.sets, gear.game
local res = {passed = 0, failed = 0}
local function check(n, ok, d) if ok then res.passed = res.passed + 1 else res.failed = res.failed + 1 end print((ok and 'PASS ' or 'FAIL ') .. n .. (d ~= nil and (': ' .. tostring(d)) or '')) end
local RF = B.STATS.damage_max_poison

local function field(c) return B.fields(c)[RF] end
local function setbuffs(c)
  local n = 0
  for _, b in ipairs(B.list(c)) do if b.key:find('^sets:') then n = n + 1 end end
  return n
end

gear.task(function()
  A.wait_for_menu(120)
  A.wait_for_game(180)
  gear.wait(2)
  local hero = W.hero()
  local types = {}
  for _, e in ipairs(hero:equipment()) do types[e.slot] = e.item.type end
  check('the hero wears slot 12 and 13 items', types[12] and types[13], tostring(types[12]) .. ' ' .. tostring(types[13]))
  local ws = hero:weapon_slots()
  local home = ws.active
  local other
  for n = 1, 5 do if n ~= home and ws.slots[n] and (ws.slots[n].main or ws.slots[n].off) then other = n break end end
  check('there is another weapon slot', other ~= nil, other)
  S.define{id = 'duo', name = 'Duo', pieces = {{type = types[12], name = 'Weapon'}, {type = types[13], name = 'Off-hand'}},
    bonuses = {[2] = {stats = {damage_max_poison = 40}}}}
  local base
  local function settle() gear.wait(1.5) end
  settle()
  local with = field(hero)
  check('one tier buff after the first poll', setbuffs(hero) == 1, setbuffs(hero))
  -- unequip: the other weapon slot takes both items off
  hero:use_weapon_slot(other)
  settle()
  local without = field(hero)
  check('bonus gone after the weapon switch', math.abs(with - without - 40) < 1, with .. ' -> ' .. without)
  check('no tier buff left', setbuffs(hero) == 0, setbuffs(hero))
  -- equip: back to the first one, twice over (no stacking)
  hero:use_weapon_slot(home)
  settle()
  check('bonus back', math.abs(field(hero) - with) < 0.01, field(hero))
  hero:use_weapon_slot(other); settle()
  hero:use_weapon_slot(home); settle()
  check('still once after more switches', math.abs(field(hero) - with) < 0.01 and setbuffs(hero) == 1, field(hero))
  -- savegames in both states
  local slotA, slotB = G.free_slot(), nil
  check('a free slot', slotA ~= nil, slotA)
  check('save with the set worn', G.save(slotA, 'settest A'))
  gear.wait(0.5)
  while G.save_pending() do gear.wait(0.5) end
  gear.wait(2)   -- the savegame is written a little after the call; the hero must not change before
  hero:use_weapon_slot(other); settle()
  slotB = G.free_slot()
  if slotB == slotA then slotB = slotA + 1 end
  check('save with the set off', G.save(slotB, 'settest B'))
  gear.wait(0.5)
  while G.save_pending() do gear.wait(0.5) end
  gear.wait(2)   -- the savegame is written a little after the call; the hero must not change before
  local function reload(slot, name)
    check('load ' .. name, G.load(slot))
    gear.wait(1)
    A.wait_for_game(120)
    gear.wait(3)
    return W.hero()
  end
  local h = reload(slotA, 'A (set worn)')
  check('after reload A: bonus once', math.abs(field(h) - with) < 0.01 and setbuffs(h) == 1, field(h) .. ' vs ' .. with .. ', buffs ' .. setbuffs(h))
  h = reload(slotB, 'B (set off)')
  check('after reload B: no bonus', math.abs(field(h) - without) < 0.01 and setbuffs(h) == 0, field(h) .. ' vs ' .. without .. ', buffs ' .. setbuffs(h))
  h = reload(slotA, 'A again')
  check('after reload A again: bonus once', math.abs(field(h) - with) < 0.01 and setbuffs(h) == 1, field(h) .. ' vs ' .. with .. ', buffs ' .. setbuffs(h))
  -- unequip while the set is worn, then reload the same save (the loaded hero is a new object)
  G.delete_save(slotA); G.delete_save(slotB)
  print(('PASSED %d FAILED %d'):format(res.passed, res.failed))
  A.quit(res.failed == 0 and 0 or 1)
end)
