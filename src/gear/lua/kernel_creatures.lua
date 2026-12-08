---------------------------------------------------------------------------------------------------------------
-- Creature changes in network games (gear.world). In single player the creature methods below change the game
-- directly. In a network game (LAN, open net) a change is never made by the call that asks for it: the call builds a
-- packet on the channel `gear.world`, this computer applies it, a client sends it to the host and the host relays it
-- to everyone but the sender. The handler is the only code that changes a copy of a creature, and it does so only
-- because a packet arrived (the same rule as gear.zones, docs/GearZones.md). The creature itself is made with the
-- engine's own create, announced to the other players (message 0x16F); the packets then give every computer's copy
-- the same level, allegiance, modifiers, look and so on.
-- Orders (order_move, order_attack, order_stop) are no packets: the computer that owns a creature drives it.
---------------------------------------------------------------------------------------------------------------
kernel.creatures = (function()
    local C = {}
    local CHAN = 'gear.world'
    local orig, applying = {}, false
    local pending = {}              -- packets whose creature has not reached this computer yet
    local WAIT = 6                  -- seconds a packet waits for its creature

    local function networked() return mp.mode() ~= 'single' end
    local function id_of(v) return type(v) == 'table' and v.id or v end

    -- the arguments of each routed method as a table with names (JSON keys) and back
    local OPS = {
        set_hp = {'v'}, set_allegiance = {'t'}, set_flags = {'word', 'set', 'clear'}, carry = {'slot', 'item'},
        copy_allegiance = {'source'}, copy_stats = {'source'}, set_level = {'level'}, set_pet = {'t'},
        set_talk = {'on'}, set_tint = {'spec'}, set_texture = {'spec'}, set_name_text = {'text'}, remove = {}, teleport = {'x', 'y', 'layer'},
        set_modifiers = {'t'}, set_temporary = {'on'},
    }

    -- colour and texture specs have integer keys in `parts`: sent as a list of pairs
    local function pack_spec(spec)
        if type(spec) ~= 'table' then return spec end
        local out = {all = spec.all}
        if spec.parts then
            out.parts = {}
            for n, v in pairs(spec.parts) do out.parts[#out.parts + 1] = {n, v} end
        end
        return out
    end
    local function unpack_spec(spec)
        if type(spec) ~= 'table' then return spec end
        local out = {all = spec.all}
        if spec.parts then
            out.parts = {}
            for _, e in ipairs(spec.parts) do out.parts[e[1]] = e[2] end
        end
        return out
    end

    local function pack(name, ...)
        local names, a = OPS[name], {...}
        local p = {}
        for i, key in ipairs(names) do
            local v = a[i]
            if key == 'spec' then v = pack_spec(v)
            elseif key == 'source' or key == 'item' then v = id_of(v)
            elseif type(v) == 'table' and next(v) == nil then v = nil end
            p[key] = v
        end
        return p
    end

    local function args_of(name, p)
        local names, a = OPS[name], {}
        for i, key in ipairs(names) do
            local v = p.a and p.a[key]
            if key == 'spec' then v = unpack_spec(v) end
            a[i] = v
        end
        return a, #names
    end

    local function wrapped(id) return world.object(id) end

    -- Applies a packet to this computer's copy. Returns the method's own answer; 'wait' when the creature is not here yet.
    local function apply(p)
        local f = orig[p.m]
        if not f then return nil, 'unknown packet' end
        local c = wrapped(p.id)
        if not c then
            if p.m == 'remove' then return true end             -- gone already
            return 'wait'
        end
        local a, n = args_of(p.m, p)
        local was = applying
        applying = true
        local ok, r1, r2 = pcall(native.force, f, c, unpack(a, 1, n))
        applying = was
        if not ok then return nil, tostring(r1) end
        return r1, r2
    end

    local function send_to_others(p, except)
        for _, pl in ipairs(mp.players()) do
            if not pl.is_local and pl.slot ~= except then mp.send(CHAN, p, pl.slot) end
        end
    end

    -- Applies a packet here and passes it on: a client sends it to the host, the host to everyone else.
    local function submit(p)
        p.src = mp.local_slot() or 1
        local r, err = apply(p)
        if r == 'wait' then return nil, 'no such creature' end
        if r == nil then return nil, err end
        if networked() then
            if mp.is_host() then send_to_others(p, nil) else mp.send(CHAN, p, 'host') end
        end
        return r
    end

    -- Buffs (gear.buffs) change the combat values in the stats block of the creature's copy on this computer. The computer that simulates the
    -- creature decides the fights, so a buff on a creature of another computer is sent there (directly to its owner, no relay): the owner
    -- applies it with the same mods and runs it down. A creature this computer simulates takes it at once, as in single player.
    local B = kernel.buffs
    local buff_apply, buff_remove = B.apply, B.remove
    local function remote_owner(id)
        if not networked() then return nil end
        local owner, me = native.object_owner(id)
        if owner and me and owner ~= me and owner >= 1 and owner <= 16 then return owner end
        return nil
    end
    function B.apply(m, target, buff, opts)
        local id = type(target) == 'table' and target.id or target
        local r, err = buff_apply(m, target, buff, opts)
        local owner = r and remote_owner(id)
        if owner then
            opts = opts or {}
            local d = type(buff) == 'table' and buff or B.defs[buff] or B.defs[m.id .. ':' .. tostring(buff)]
            local strength = opts.strength or 1
            local source = opts.source and (type(opts.source) == 'table' and opts.source.id or opts.source) or 0
            mp.send(CHAN, {m = 'buff', id = id, key = opts.key or d.id, mods = B.mods_of(d, strength), seconds = opts.seconds or d.seconds or 0,
                overlay = opts.overlay or d.overlay or 0, source = source, ability = opts.ability or 0}, owner)
        end
        return r, err
    end
    function B.remove(target, key)
        local id = type(target) == 'table' and target.id or target
        local owner = remote_owner(id)
        if owner then mp.send(CHAN, {m = 'unbuff', id = id, key = key}, owner) end
        return buff_remove(target, key)
    end
    local function receive_buff(p)
        if not native.object(p.id) then return false end
        if p.m == 'buff' then
            return native.buff_apply(p.id, tostring(p.key), p.mods or {}, tonumber(p.seconds) or 0, tonumber(p.overlay) or 0, tonumber(p.source) or 0,
                tonumber(p.ability) or 0)
        end
        return native.buff_remove(p.id, tostring(p.key))
    end

    -- A packet that came over the network (kernel_net.lua hands it here): apply it, wait for the creature if it is not here, relay it (host).
    function C.receive(from, p)
        if type(p) ~= 'table' or type(p.m) ~= 'string' or type(p.id) ~= 'number' or not from then return end
        p.src = from.slot
        if p.m == 'buff' or p.m == 'unbuff' then
            if not receive_buff(p) then pending[#pending + 1] = {p = p, deadline = native.time() + WAIT, buff = true} end
            return
        end
        local r = apply(p)
        if r == 'wait' then
            pending[#pending + 1] = {p = p, deadline = native.time() + WAIT}
        end
        if mp.is_host() then send_to_others(p, from.slot) end
    end

    -- Every frame: the packets that waited for their creature.
    function C.pump()
        if #pending == 0 then return end
        local now, keep = native.time(), {}
        for _, e in ipairs(pending) do
            local r = e.buff and (receive_buff(e.p) and true or 'wait') or apply(e.p)
            if r == 'wait' and now < e.deadline then keep[#keep + 1] = e end
        end
        pending = keep
    end

    -- Whether creature changes work now: single player as native.world_changes, a network game when the mod channel is up (LAN, open net).
    function C.ready()
        if native.world_changes() then return true end
        local mode = mp.mode()
        return (mode == 'lan' or mode == 'open') and native.hero() ~= nil
    end

    -- the routed methods: a creature that is a hero keeps the single player behaviour (a refusal in a network game)
    for name in pairs(OPS) do
        local f = creature_mt[name]
        orig[name] = f
        creature_mt[name] = function(self, ...)
            if applying or not networked() or self.id <= 16 then return f(self, ...) end
            local r, err = submit{m = name, id = self.id, a = pack(name, ...)}
            return r, err
        end
    end

    -- A body made for a creature the mod asks for: the engine's own create in a network game (announced to the other players), else the
    -- single player create.
    function C.spawn_native(type_id, x, y, layer)
        if networked() then return native.body_create(type_id, x, y, layer) end
        return native.spawn(type_id, x, y, layer)
    end

    C._test = {apply = apply, orig = orig}
    return C
end)()

-- creature:owner() -> the player slot of the computer that simulates the creature (the heroes' ids 1..16 are the slots); nil if there is no such
-- creature. creature:owned_here() -> whether this computer simulates it: always true in single player. A mod that acts on creatures of its own
-- (orders, one packet per creature) checks it, so that in a network game one computer acts for each creature.
function creature_mt:owner()
    local owner = native.object_owner(self.id)
    return owner
end
function creature_mt:owned_here()
    if not native.object(self.id) then return false end
    if mp.mode() == 'single' then return true end
    local owner, me = native.object_owner(self.id)
    return owner ~= nil and owner == me
end

function world.can_change() return kernel.creatures.ready() end
