-- The dialogue panel (game/ui/dialogue.rml, docs/adr-022-guide-and-hermit.md
-- decision 2). The engine holds the conversation; this only shows it, and
-- only touches an element whose text changed (the HUD's rule). E or a click
-- in the window goes on -- the mouse stays captured, so the camera still
-- looks -- and walking away is the engine's to notice.

local prose = require("widgets").prose
local keys = require("widgets").keys

dialogue = {}

local doc
local open = false
local shown = {}

function dialogue.init(ctx)
	doc = ctx:LoadDocument("game/ui/dialogue.rml")
	return doc ~= nil
end

function dialogue.is_open() return open end

local function set(id, text)
	if shown[id] == text then return end
	shown[id] = text
	doc:GetElementById(id).inner_rml = keys(prose(text))
end

-- Every frame. `hidden`: something covers the play view (the pause menu,
-- the map), and the panel goes with the HUD.
function dialogue.update(hidden)
	if not doc then return end
	local d = engine.dialogue()
	if not d or hidden then
		if open then
			open = false
			shown = {}
			doc:Hide()
		end
		return
	end
	set("speaker", d.speaker)
	set("text", d.text)
	set("more", d.line < d.lines and "[E] go on" or "[E] done")
	if not open then
		open = true
		doc:Show()
	end
end

return dialogue
