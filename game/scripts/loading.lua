-- The loading screen (game/ui/loading.rml). The engine decides when the world
-- is ready and how dark the screen is (main.cpp's loading_frame,
-- engine.player().loading); this only draws it, and the main menu holds it up
-- from the click until the engine has taken over (loading.hold). It takes every key until the
-- fade begins: from then on the player is standing in the world and the
-- controls are theirs.

loading = {}

local doc
local shown = false
local dark = 0
local held = false

function loading.init(ctx)
	doc = ctx:LoadDocument("game/ui/loading.rml")
	return doc ~= nil
end

-- Is it still holding the player back? Not while it is only fading.
function loading.is_open() return dark >= 1 end

-- Up whatever the engine says: the main menu's, from the click on Play to the
-- engine's own first word -- or, playing another world, to the end of this
-- process. hold(false) is for a request refused.
function loading.hold(on)
	held = on
	loading.update()
end

function loading.update()
	if not doc then return end
	local p = engine.player()
	dark = p and p.loading or 0
	if dark > 0 then held = false elseif held then dark = 1 end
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
