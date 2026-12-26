-- The sleep screen (game/ui/sleep.rml). The engine does the sleep (main.cpp's
-- try_sleep / sleep_frame: the game paused, the clock to morning, the health
-- full); this only draws how dark the screen is, which the engine fades, and
-- says which morning it is. It takes every key while it is up.
--
-- Global, because the document's inline handlers run in the global
-- environment.

local esc = require("widgets").escape

sleep = {}

local doc
local open = false

function sleep.init(ctx)
	doc = ctx:LoadDocument("game/ui/sleep.rml")
	return doc ~= nil
end

function sleep.is_open() return open end

function sleep.update()
	if not doc then return end
	local p = engine.player()
	local dark = p and p.sleep or 0
	if dark > 0 then
		if not open then
			open = true
			doc:GetElementById("day").inner_rml = esc("Day " .. tostring(p.sleep_day or 0))
			doc:GetElementById("what").inner_rml = esc("You sleep until morning.")
			doc:Show()
		end
		-- The words only once it is nearly dark, so the fade reads as a fade.
		local words = string.format("%.2f", math.max(0, math.min(1, (dark - 0.6) / 0.4)))
		doc:GetElementById("orn").style.opacity = words
		doc:GetElementById("day").style.opacity = words
		doc:GetElementById("what").style.opacity = words
		doc.style.opacity = string.format("%.2f", dark)
	elseif open then
		open = false
		doc:Hide()
	end
end

return sleep
