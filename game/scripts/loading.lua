-- The loading screen (game/ui/loading.rml). The engine decides when the world
-- is ready and how dark the screen is (main.cpp's loading_frame,
-- engine.player().loading); this only draws it. It takes every key until the
-- fade begins: from then on the player is standing in the world and the
-- controls are theirs.

loading = {}

local doc
local shown = false
local dark = 0

function loading.init(ctx)
	doc = ctx:LoadDocument("game/ui/loading.rml")
	return doc ~= nil
end

-- Is it still holding the player back? Not while it is only fading.
function loading.is_open() return dark >= 1 end

function loading.update()
	if not doc then return end
	local p = engine.player()
	dark = p and p.loading or 0
	if dark > 0 then
		if not shown then
			shown = true
			doc:Show()
		end
		doc.style.opacity = string.format("%.2f", dark)
	elseif shown then
		shown = false
		doc:Hide()
	end
end

return loading
