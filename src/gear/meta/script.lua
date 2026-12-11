---@meta _
-- Sacred Gear: the game's script variables.

-- ## Script variables (gear.script)

-- path gear.script
--- The variables of the game's own scripts (`SetVar`, `IncVar`, `IsVarEq` ... in the script sets), which quests and dialogs
--- keep their state in: the same names the scripts use. Only variables the loaded scripts name exist; a mod cannot add
--- new ones. Changing one is a state change: send it as a message through a channel (`gear.net`) and write it in the
--- handler, so the host applies it. Writing works in single player only (in a network game the server's scripts own them).
--- Names are matched in any case: the game's script compiler keeps them in lower case.
---@class GearScript
local GearScript = {}

--- The script variables, by name, with their values; with `prefix`, only those whose name starts with it.
---@param prefix? string
---@return table<string, integer>? vars
---@return string? message Why not (`'not available in this build'` ...).
function GearScript.vars(prefix) end

--- One script variable's value; nil if there is no such variable.
---@param name string
---@return integer? value
function GearScript.var(name) end

--- Sets a script variable (single player). The scripts see the new value at once: the next condition (`IsVarEq` ...)
--- that reads it, and texts that show it (`VAR(name)`).
---@param name string Up to 31 characters.
---@param value integer A 32-bit integer.
---@return boolean? ok
---@return string? message `'no such variable'`, `'single player only'` ...
function GearScript.set_var(name, value) end
