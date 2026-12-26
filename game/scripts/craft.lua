-- Crafting, inside the inventory document (game/ui/inventory.rml) --
-- docs/adr-009-materials-recipes-construction.md.
--
-- The engine lists only what the player KNOWS: a recipe is learned once
-- every material in its cost has been held at least once, so an empty list
-- is not a bug, it is someone who has picked nothing up yet. Each recipe
-- arrives with what it needs, what the player has of it, and why it cannot
-- be made right now, so nothing here has to reason about the inventory. Of
-- those it shows only what is made where the player is (made_at).
--
-- A click on a row makes the thing. A row that cannot be made says why on
-- itself rather than refusing silently.
--
-- At a station that mends things there is a second tab, Repair: everything the
-- player has that is worn and is mended HERE, and what it takes (docs/adr-034).
--
-- Global, because the document's inline handlers run in the global
-- environment.

local widgets = require("widgets")

craft = {}

local doc
local shown                -- the list's last content, so RmlUi is not relaid out every frame
local hover                -- the recipe id under the mouse, for the info panel

local function esc(s)
	return (tostring(s):gsub("&", "&amp;"):gsub("<", "&lt;"):gsub(">", "&gt;"))
end

local showing = "make"     -- the tab

function craft.init(d)
	doc = d
	showing = "make"
	shown = nil
	hover = nil
end

-- What it costs: "Wood x3" when that is in the bag, "Wood x3 (have 1)" when
-- it is not. Showing both numbers always reads as a fraction and nobody can
-- tell which way round it goes.
local function cost_rml(r)
	local parts = {}
	for _, c in ipairs(r.cost) do
		local short = c.have < c.need
		parts[#parts + 1] = string.format('<span class="%s">%s x%d%s</span>',
			short and "short" or "ok", esc(c.name), c.need,
			short and string.format(" (have %d)", c.have) or "")
	end
	return table.concat(parts, "&nbsp;&nbsp;")
end

function craft.click(event, id)
	if not widgets.left(event) then return end
	local ok, why = engine.craft(id)
	-- A craft that worked is heard from the engine ("craft"); one refused here.
	if not ok then engine.sound("ui_error") end
	if not ok and why ~= "" then engine.log("craft " .. id .. ": " .. why) end
	-- The engine says what happened on the HUD's message line; refresh so
	-- the counts and the greying follow at once.
	if inventory then inventory.refresh() end
end

function craft.hover(id)
	hover = id
end

function craft.tab(which)
	engine.sound("ui_click")
	showing = which
	hover = nil
	if inventory then inventory.refresh() end
end

function craft.mend(event, place)
	if not widgets.left(event) then return end
	local ok = engine.repair(place)
	if not ok then engine.sound("ui_error") end
	if inventory then inventory.refresh() end
end

local function percent(c)
	return c <= 0 and "broken" or string.format("%d%%", math.max(1, math.min(99, math.floor(100 * c + 0.5))))
end

local function repair_rows(list)
	local rows = {}
	if #list == 0 then
		rows[1] = '<div class="none">Nothing you have needs mending here.</div>'
	end
	for _, r in ipairs(list) do
		local c = r.cost
		local note = ""
		if c.have < 1 then
			note = '<div class="why">Not enough materials</div>'
		elseif c.have < c.need then
			note = string.format('<div class="why">With %d: to %s</div>', c.have, percent(r.after))
		end
		rows[#rows + 1] = string.format(
			'<div class="crow%s" onmousedown="craft.mend(event, %d)">' ..
			'<div class="pic"><img src="icon:%s"/>%s</div><div class="body"><div class="nm">%s%s</div>' ..
			'<div class="cost">%s &nbsp; %s</div>%s</div></div>',
			c.have < 1 and " off" or "", r.place, r.id, hud.condition_rml(r.condition, 34), esc(r.name),
			r.worn and ' <span class="n">worn</span>' or "", percent(r.condition), cost_rml({cost = {c}}), note)
	end
	return table.concat(rows)
end

local function show_list(rml)
	if rml == shown then return end
	shown = rml
	local el = doc:GetElementById("craftlist")
	if el then el.inner_rml = rml end
end

-- What the info panel shows for the row under the mouse, or nil.
function craft.info_rml()
	if not hover then return nil end
	for _, r in ipairs(engine.recipes()) do
		if r.id == hover then
			local out = {"<h2>" .. esc(r.name) .. "</h2>"}
			if r.description ~= "" then out[#out + 1] = "<p>" .. esc(r.description) .. "</p>" end
			for _, c in ipairs(r.cost) do
				out[#out + 1] = string.format('<div class="stat">%s <span>%d</span> &nbsp; in the bag: %d</div>',
					esc(c.name), c.need, c.have)
			end
			if r.station ~= "" then
				out[#out + 1] = string.format('<div class="stat">Made at a <span>%s</span></div>',
					esc((r.station:gsub("_", " "))))
			end
			if r.builds then
				out[#out + 1] = "<p>Built with the hammer, not made here.</p>"
			elseif r.can_make then
				out[#out + 1] = "<p>Click to make it.</p>"
			else
				out[#out + 1] = "<p>" .. esc(r.blocked) .. "</p>"
			end
			return table.concat(out)
		end
	end
	return nil
end

-- What is made HERE and nowhere else: a station's own recipes while it is in
-- use, the hands' own with none. Also the names of the stations the rest are
-- made at, for the hands' list to say where to go.
local function made_at(list, here)
	local mine, seen, others = {}, {}, {}
	for _, r in ipairs(list) do
		if r.station == here then mine[#mine + 1] = r
		elseif r.station ~= "" and not seen[r.station] then
			seen[r.station] = true
			local n = r.station:gsub("_", " ")
			others[#others + 1] = (n:find("^[aeiou]") and "an " or "a ") .. n
		end
	end
	return mine, others
end

function craft.refresh()
	if not doc then return end
	local station_name, station_id = engine.station()
	local here = station_id or ""
	local list, others = made_at(engine.recipes(), here)
	local title = doc:GetElementById("crafttitle")
	if title then
		local t = (station_name and station_name ~= "") and ("At the " .. string.lower(station_name)) or "Crafting by hand"
		if title.inner_rml ~= t then title.inner_rml = t end
	end
	local mending = engine.repairs()
	if not mending then showing = "make" end
	doc:GetElementById("tabs"):SetClass("on", mending ~= nil)
	doc:GetElementById("tabmake"):SetClass("on", showing == "make")
	doc:GetElementById("tabrepair"):SetClass("on", showing == "repair")
	if showing == "repair" then show_list(repair_rows(mending)) return end
	local rows = {}
	if #list == 0 then
		rows[#rows + 1] = string.format('<div class="none">Nothing %s yet. Pick things up: a recipe is learned ' ..
			'once you have held everything it needs.</div>', here ~= "" and "to make here" or "to make")
	end
	local last_cat = nil
	for _, r in ipairs(list) do
		local cat = r.category
		if cat ~= last_cat then
			last_cat = cat
			rows[#rows + 1] = string.format('<div class="cat">%s</div>', esc(cat))
		end
		local cls = "crow"
		if not r.can_make then cls = cls .. " off" end
		if r.builds then cls = cls .. " builds" end
		local note = ""
		if not r.can_make and r.blocked ~= "" then
			note = string.format('<div class="why">%s</div>', esc(r.blocked))
		end
		local count = r.count > 1 and string.format(' <span class="n">x%d</span>', r.count) or ""
		-- A build recipe's output is a PIECE, which has no item icon (the
		-- piece table is phase 2), so it borrows its first material's.
		local icon = r.output
		if r.builds and r.cost[1] then icon = r.cost[1].id end
		rows[#rows + 1] = string.format(
			'<div class="%s" onmousedown="craft.click(event, \'%s\')" onmouseover="craft.hover(\'%s\')">' ..
			'<img src="icon:%s"/><div class="body"><div class="nm">%s%s</div>' ..
			'<div class="cost">%s</div>%s</div></div>',
			cls, r.id, r.id, icon, esc(r.name), count, cost_rml(r), note)
	end
	if here == "" and #others > 0 then
		local last = table.remove(others)
		local where = #others > 0 and table.concat(others, ", ") .. " and " .. last or last
		rows[#rows + 1] = string.format('<div class="none">You also know things made at %s.</div>', esc(where))
	end
	show_list(table.concat(rows))
end

return craft
