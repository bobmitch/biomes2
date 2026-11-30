-- The journal (J, game/ui/journal.rml): one timestamped log of what has
-- happened, newest first, grouped by day and filtered by category.
-- docs/adr-009-materials-recipes-construction.md, decision 4.
--
-- A toast was not a separate thing: it is an entry that announced itself,
-- and it is still here afterwards. That is the whole reason the log and the
-- toasts are one list -- nothing has to be recorded twice.
--
-- Global, because the document's inline handlers run in the global
-- environment.

journal = {}

local doc
local open = false
local filter = "all"
local shown              -- the list's last content
local shown_tabs

local TABS = {
	{id = "all", label = "All"},
	{id = "recipe", label = "Recipes"},
	{id = "craft", label = "Made"},
	{id = "build", label = "Built"},
	{id = "combat", label = "Fights"},
	{id = "death", label = "Deaths"},
}

local function esc(s)
	return (tostring(s):gsub("&", "&amp;"):gsub("<", "&lt;"):gsub(">", "&gt;"))
end

function journal.init(ctx)
	doc = ctx:LoadDocument("game/ui/journal.rml")
	if not doc then
		engine.log("journal: could not load game/ui/journal.rml")
		return false
	end
	return true
end

function journal.is_open() return open end

function journal.open()
	if open or not doc then return end
	open = true
	shown = nil
	shown_tabs = nil
	engine.capture_mouse(false)
	journal.refresh()
	doc:Show()
end

function journal.close(recapture)
	if not open then return end
	open = false
	doc:Hide()
	if recapture ~= false then engine.capture_mouse(true) end
end

function journal.toggle()
	if open then journal.close() else journal.open() end
end

function journal.set_filter(id)
	filter = id
	shown = nil
	shown_tabs = nil
	journal.refresh()
end

local function tabs_rml()
	local out = {}
	for _, t in ipairs(TABS) do
		out[#out + 1] = string.format('<div class="tab%s" onmousedown="journal.set_filter(\'%s\')">%s</div>',
			filter == t.id and " on" or "", t.id, t.label)
	end
	return table.concat(out)
end

function journal.refresh()
	if not doc then return end
	local tr = tabs_rml()
	if tr ~= shown_tabs then
		shown_tabs = tr
		doc:GetElementById("tabs").inner_rml = tr
	end
	local rows = {}
	local last_day = nil
	local n = 0
	for _, e in ipairs(engine.journal(0)) do
		if filter == "all" or e.cat == filter then
			n = n + 1
			if e.day ~= last_day then
				last_day = e.day
				rows[#rows + 1] = string.format('<div class="day">Day %d</div>', e.day)
			end
			local h = math.floor(e.hour)
			local m = math.floor((e.hour - h) * 60)
			-- Only an id the item table knows: a recipe's subject may be a
			-- PIECE (the workbench), which has no icon, and RmlUi draws an
			-- image it cannot load as a white box.
			local icon = '<div class="pad"></div>'
			if e.subject and e.subject ~= "" and engine.item(e.subject) then
				icon = string.format('<img src="icon:%s"/>', e.subject)
			end
			rows[#rows + 1] = string.format(
				'<div class="entry %s%s"><div class="when">%02d:%02d</div>%s<div class="what">%s</div></div>',
				esc(e.cat), e.toast and " toast" or "", h, m, icon, esc(e.text))
		end
	end
	if n == 0 then
		rows[#rows + 1] = '<div class="none">Nothing written down yet.</div>'
	end
	local rml = table.concat(rows)
	if rml ~= shown then
		shown = rml
		doc:GetElementById("list").inner_rml = rml
	end
end

function journal.update()
	if not open then return end
	-- A click on no element went to the game and captured the mouse.
	if engine.captured() then journal.close(false) return end
	journal.refresh()
end

return journal
