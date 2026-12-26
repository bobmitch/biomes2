-- The death screen (game/ui/death.rml). The engine has already done the
-- death (main.cpp's die_and_wake: a grave where they fell, everything
-- carried in it, waking at the bed or the spawn); this is the moment the
-- player is told, over the place they wake. It opens when the engine's
-- death count rises and goes after a few seconds or a click.
--
-- Global, because the document's inline handlers run in the global
-- environment.

local esc = require("widgets").escape
local prose = require("widgets").prose

death = {}

local doc
local open = false
local seen = 0          -- the engine's death count already shown
local left = 0
local kHold = 4.0       -- seconds

function death.init(ctx)
	doc = ctx:LoadDocument("game/ui/death.rml")
	local p = engine.player()
	seen = p and p.deaths or 0   -- a script reload must not replay an old death
	return doc ~= nil
end

function death.is_open() return open end

function death.close()
	if not open then return end
	open = false
	doc:Hide()
	engine.set_paused(false)
end

-- Up, saying what happened. Also what a still of it calls (--ui "death.show(true, false)").
function death.show(grave, bed)
	local where = bed and "You wake in your bed." or "You wake where you began."
	local what = grave and "Everything you carried lies in a grave where you fell -- it is on your map."
		or "You carried nothing."
	doc:GetElementById("what").inner_rml = prose(what) .. "<br/>" .. esc(where)
	open = true
	left = kHold
	engine.set_paused(true)
	doc:Show()
end

function death.update(dt)
	if not doc then return end
	local p = engine.player()
	if p and p.deaths > seen then
		seen = p.deaths
		death.show(p.death_grave, p.death_bed)
	end
	if open then
		left = left - dt
		if left <= 0 then death.close() end
	end
end

return death
