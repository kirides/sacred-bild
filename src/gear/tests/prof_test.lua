-- Test of the per-mod profiler (SACREDGEAR_PROF, kernel.lua) outside the game: the native side is mocked, the clock is driven by the handlers.
-- Run with LuaJIT from the repository root:
--     SACREDGEAR_PROF=1 luajit src/gear/tests/prof_test.lua       (PowerShell: $env:SACREDGEAR_PROF = '1' first)
-- Exit code 0: all passed.

local lua_dir = arg and arg[1] or 'src/gear/lua'
local failures, passes = 0, 0
local function ok(cond, name)
    if cond then passes = passes + 1 else failures = failures + 1; print('FAIL ' .. name) end
end

local files, logs, clock = {}, {}, 0
local EMPTY = {buff_ended = true, ui_events = true, ui_take_typed = false, ui_keys = true, ui_pressed = true}   -- natives the tick polls that return lists
local native = setmetatable({
    log = function(s) logs[#logs + 1] = s; local n = s:match('spend (%d+)$'); if n then clock = clock + n / 1000 end end,
    mod_dirs = function() local t = {}; for d in pairs(files) do t[#t + 1] = d end; table.sort(t); return t end,
    read_file = function(dir, rel) local f = files[dir] and files[dir][rel]; if f then return f end; return nil, 'cannot read the file' end,
    load = function(text, name, env) local c, err = loadstring(text, name); if not c then return nil, err end; setfenv(c, env); return c end,
    time = function() return clock end,
    mp_info = function() return {network = true, is_host = false} end,
    version = 'test',
    auto_mods = function() return {'alpha', 'beta'} end,   -- automation names the mods, so none has to be switched on first
    auto_state = function() return {} end,
    ui_state = function() return {available = true, mode = 'game', mouse_x = 0, mouse_y = 0, screen_left = 0, screen_top = 0, screen_right = 1024, screen_bottom = 768} end,
    ui_windows = function() return {} end,
    ui_pad = function() return 0, 0, 0 end,
    ui_text_size = function(text) return #text * 7, 14 end,
}, {__index = function(_, k) if k:find('^auto_') then return nil end; if EMPTY[k] then return function() return {} end end; return function() end end})

-- Each handler "takes" a number of milliseconds: print('spend 2') moves the mocked clock by 2 ms (mods have no globals but print).
files.alpha = {['mod.lua'] = "return {id = 'alpha'}", ['main.lua'] = [[
    gear.on('frame', function() print('spend 2') end)
    gear.on('draw', function() print('spend 3') end)
    gear.on('simulation.tick', function() print('spend 5') end)
    gear.on('beta.go', function() print('spend 1') end)
]]}
files.beta = {['mod.lua'] = "return {id = 'beta'}", ['main.lua'] = [[
    gear.on('frame', function() print('spend 1'); gear.emit('beta.go'); print('spend 1') end)
    gear.on('simulation.tick', function() print('spend 10') end)
    gear.after(0.05, function() print('spend 4') end)
]]}

local source = {}
for line in assert(io.open(lua_dir .. '/kernel.parts', 'rb')):lines() do
    line = line:gsub('%s+$', '')
    if line ~= '' and line:sub(1, 1) ~= '#' then
        local f = assert(io.open(lua_dir .. '/' .. line, 'rb'))
        source[#source + 1] = f:read('*a')
        f:close()
    end
end
local kernel = assert(loadstring(table.concat(source), '=kernel'))(native)
assert(kernel.prof, 'run with SACREDGEAR_PROF set')
kernel.load()
logs = {}

-- 0.1 s steps: one simulation tick per frame; clock moves 0.1 s a frame: the first report comes after about 40 frames
for _ = 1, 45 do kernel.tick(0.1); clock = clock + 0.1 end
local mods, hdr = {}, nil
for _, l in ipairs(logs) do
    local f = {}
    for part in (l .. '|'):gmatch('([^|]*)|') do f[#f + 1] = part end
    if f[1] == 'PROFM' and f[3] == 'hdr' then hdr = f end
    if f[1] == 'PROFM' and f[3] == 'mod' then mods[f[4]] = f end
end
ok(hdr ~= nil, 'a PROFM header line')
if hdr then
    ok(hdr[4] == 'client', 'role from mp_info: ' .. tostring(hdr[4]))
    ok(tonumber(hdr[6]) >= 40, 'frames counted: ' .. tostring(hdr[6]))
    ok(tonumber(hdr[9]) >= 40, 'simulation ticks counted: ' .. tostring(hdr[9]))
end
local a, b = mods.alpha, mods.beta
ok(a and b, 'a PROFM line for each mod')
if a and b then
    -- columns: 5 frame, 6 draw, 7 sim, 8 timer, 9 task, 10 net, 11 pipe, 12 input, 13 ui, 14 other, 15 idle, 16 total, 17 worst frame, 18 worst sim, 19 calls
    local n = tonumber(hdr[6])
    ok(math.abs(tonumber(a[5]) - 2 * n) < 1e-6, 'alpha frame ms: ' .. a[5])
    ok(math.abs(tonumber(a[6]) - 3 * n) < 1e-6, 'alpha draw ms: ' .. a[6])
    ok(math.abs(tonumber(a[7]) - 5 * tonumber(hdr[9])) < 1e-6, 'alpha sim ms: ' .. a[7])
    -- beta's frame handler emits an event to alpha: the nested 1 ms is alpha's (as 'other'), not beta's
    ok(math.abs(tonumber(b[5]) - 2 * n) < 1e-6, 'beta frame ms is without the nested handler: ' .. b[5])
    ok(math.abs(tonumber(a[14]) - n) < 1e-6, 'alpha other ms (the handler beta triggered): ' .. a[14])
    ok(math.abs(tonumber(b[7]) - 10 * tonumber(hdr[9])) < 1e-6, 'beta sim ms: ' .. b[7])
    ok(tonumber(b[8]) >= 4, 'beta timer ms: ' .. b[8])
    ok(math.abs(tonumber(a[18]) - 5) < 1e-6 and math.abs(tonumber(b[18]) - 10) < 1e-6, 'worst simulation tick per mod')
    ok(math.abs(tonumber(a[17]) - 11) < 1e-6 or math.abs(tonumber(a[17]) - 10) < 1e-6, 'worst frame of alpha (frame + draw + sim + nested): ' .. a[17])
    ok(a[20]:find('simulation.tick='), 'top list names the costly handler: ' .. a[20])
end

-- PROF_TEST_LOG=<file>: the log lines, for tools/gear_prof_report.py
local dump = os.getenv('PROF_TEST_LOG')
if dump then
    local f = assert(io.open(dump, 'w'))
    for _, l in ipairs(logs) do f:write(l, string.char(10)) end
    f:close()
end
print(('%d passed, %d failed'):format(passes, failures))
if failures > 0 then for _, l in ipairs(logs) do if l:find('error') then print('  log: ' .. l) end end end
os.exit(failures == 0 and 0 or 1)
