-- Self test of the events item.equip / item.unequip (Sacred.exe -gear-auto -gear-load=1 -gear-instance=equip -gear-mods=equiptest):
-- the hero switches weapon slots and uses a backpack piece of armour; the events must name the hero, the slot and the item.
if not gear.auto then return end
local A, W = gear.auto, gear.world
local res = {passed = 0, failed = 0}
local function check(n, ok, d) if ok then res.passed = res.passed + 1 else res.failed = res.failed + 1 end print((ok and 'PASS ' or 'FAIL ') .. n .. (d ~= nil and (': ' .. tostring(d)) or '')) end
local log = {}
gear.on('item.equip', function(e) log[#log + 1] = {'equip', e} print(('equip   creature %d slot %d item %d type %d'):format(e.id, e.slot, e.item_id, e.type)) end)
gear.on('item.unequip', function(e) log[#log + 1] = {'unequip', e} print(('unequip creature %d slot %d item %d type %d'):format(e.id, e.slot, e.item_id, e.type)) end)

gear.task(function()
  A.wait_for_menu(120)
  A.wait_for_game(180)
  gear.wait(2)
  local hero = W.hero()
  local before = #log
  -- the weapon slot keys: the engine's own unequip and equip
  for n = 2, 5 do
    local ws = hero:weapon_slots()
    if ws and ws.slots[n] and (ws.slots[n].main or ws.slots[n].off) and ws.active ~= n then
      print('switching to weapon slot ' .. n)
      hero:use_weapon_slot(n)
      gear.wait(1)
      break
    end
  end
  check('the weapon switch raised events', #log > before, #log - before)
  local sawEquip, sawUnequip
  for i = before + 1, #log do
    if log[i][1] == 'equip' then sawEquip = true else sawUnequip = true end
    check('event names the hero', log[i][2].id == hero.id, log[i][2].id)
    check('slot is a weapon slot', log[i][2].slot == 12 or log[i][2].slot == 13, log[i][2].slot)
  end
  check('an equip and an unequip', sawEquip and sawUnequip)
  -- an item of the backpack: use_item on a piece of armour puts it on
  local pack = gear.inv.container('backpack')
  local mark = #log
  for _, it in ipairs(pack:items()) do
    if it.kind == W.ENUMS.item_kind.HELMET or it.kind == W.ENUMS.item_kind.BELT or it.kind == W.ENUMS.item_kind.RING then
      print('using ' .. tostring(it.type_name))
      hero:use_item(it)
      gear.wait(1)
      break
    end
  end
  print('using a backpack item raised ' .. (#log - mark) .. ' events')
  print(('PASSED %d FAILED %d'):format(res.passed, res.failed))
  A.quit(res.failed == 0 and 0 or 1)
end)
