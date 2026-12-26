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

local widgets = require("widgets")
local prose = widgets.prose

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
	{id = "dialogue", label = "Spoken"},
	{id = "skills", label = "Skills"},
}


local function esc(s)
	return (tostring(s):gsub("&", "&amp;"):gsub("<", "&lt;"):gsub(">", "&gt;"))
end

-- The Skills tab is not a filter of the log: it is the panel of what the
-- character is good at (docs/adr-019-skills.md). Each skill's level, a bar
-- for the way to the next, what it does now, and the next perk.
local GROUPS = {
	{id = "movement", label = "Movement"},
	{id = "weapons", label = "Weapons"},
	{id = "uses", label = "Weapon uses"},
	{id = "gathering", label = "Gathering"},
}

local function skills_rml()
	local list = engine.skills()
	if #list == 0 then return '<div class="none">No skills table loaded.</div>' end
	local rows = {}
	local function row(s)
		local share = 0
		if s.level >= 100 then share = 100
		elseif s.need > 0 then share = math.floor(100 * s.progress / s.need) end
		local perk = ""
		if s.next_perk ~= "" then
			perk = string.format('<div class="perk">%s at %d</div>', esc(s.next_perk), s.next_perk_at)
		end
		rows[#rows + 1] = string.format(
			'<div class="skill"><div class="sname">%s</div><div class="slevel">%d</div>' ..
			'<div class="sbar"><div class="sfill" style="width: %d%%;"></div></div>' ..
			'<div class="sfx">%s%s</div></div>',
			-- Untrained, what it WILL do says more than a row of "+0%".
			esc(s.name), s.level, share,
			esc(s.value < 1 and s.description ~= "" and s.description or table.concat(s.benefits, ", ")), perk)
	end
	local seen = {}
	for _, g in ipairs(GROUPS) do
		local any = false
		for _, s in ipairs(list) do
			if s.group == g.id and not s.hidden then
				if not any then rows[#rows + 1] = string.format('<div class="day">%s</div>', g.label); any = true end
				row(s)
			end
			if s.group == g.id then seen[s.id] = true end
		end
	end
	-- A group the table names that this script does not know still shows.
	local other = false
	for _, s in ipairs(list) do
		if not seen[s.id] and not s.hidden then
			if not other then rows[#rows + 1] = '<div class="day">Other</div>'; other = true end
			row(s)
		end
	end
	return table.concat(rows)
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
	engine.sound("ui_open")
	engine.capture_mouse(false)
	journal.refresh()
	doc:Show()
end

function journal.close(recapture)
	if not open then return end
	open = false
	engine.sound("ui_close")
	doc:Hide()
	if recapture ~= false then engine.capture_mouse(true) end
end

-- A press beside the panel closes it.
function journal.outside(event)
	if widgets.on_body(event) then journal.close() end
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
	if filter == "skills" then
		local rml = skills_rml()
		if rml ~= shown then
			shown = rml
			doc:GetElementById("list").inner_rml = rml
		end
		return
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
				esc(e.cat), e.toast and " toast" or "", h, m, icon, prose(e.text))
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
