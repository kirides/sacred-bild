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

--- Runs a function of the game's scripts (a `FunkCode` function by its name, such as a dialog's `Dialog:...` or a quest's
--- `QIS_OnEnter<id>`) for the local hero, as the game's dialogs do (single player).
---@param name string Up to 63 characters.
---@return boolean? result The function's result; nil if it could not run.
---@return string? message `'no such function'`, `'single player only'`, `'no hero'`, `'not available in this build'` ...
function GearScript.call(name) end

--- A quest's state: whether the start code set it up (`SetUpQuest`) and whether it has started; `bits` is the raw state.
---@param id integer The quest id.
---@return {set_up: boolean, started: boolean, bits: integer}? state
---@return string? message `'no such quest'` ...
function GearScript.quest_state(id) end

--- Starts a quest for the local hero the way the script command `TriggerQuest(id)` does (single player): the quest's trigger
--- function decides, then the quest starts (`QIS_OnEnter<id>` runs, the quest book shows it). With `force` the trigger is
--- not asked. The quest must be set up (`SetUpQuest` in the start code) and not started yet.
---@param id integer
---@param force? boolean
---@return boolean? ok
---@return string? message `'the quest is not set up (SetUpQuest in the start code)'`, `'the quest has started already'`,
--- `"the quest's trigger condition is not met"` ...
function GearScript.start_quest(id, force) end
