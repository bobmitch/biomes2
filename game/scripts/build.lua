-- The build menu (right mouse with the hammer in hand, game/ui/build.rml).
-- docs/adr-009-materials-recipes-construction.md, decisions 2 and 10.
--
-- THE HAMMER IS WHAT OPENS THIS. A construction piece is placed, never made
-- into the bag, so it has no row in the inventory's crafting column and
-- there is no step where you carry a wall around: taking the hammer out IS
-- entering build mode, and this is the list of what that mode can put down.
-- The wheel still quick-swaps between the same entries without opening
-- anything, for the piece you are using over and over.
--
-- The engine lists only what the player KNOWS -- a recipe is learned once
-- every material in its cost has been held at least once -- and hands each
-- row its cost, what is in the bag, and why it cannot be made right now, so
-- nothing here reasons about the inventory. Whether it may go WHERE you are
-- pointing is a different question, answered every frame by the ghost and
-- said on the crosshair line; this menu only picks what is in hand.
--
-- Global, because the document's inline handlers run in the global
-- environment.

local widgets = require("widgets")

build = {}

local doc
local open = false
local filter = "all"
local shown                -- the grid's last content, so RmlUi is not relaid out every frame
local shown_tabs
local shown_foot
local hover                -- the recipe id under the mouse, for the footer

local function esc(s)
	return (tostring(s):gsub("&", "&amp;"):gsub("<", "&lt;"):gsub(">", "&gt;"))
end

-- "building/walls" is a path in the recipe table; the tab is its last part,
-- capitalised. Deriving it means a new category is one more recipe row and
-- no script change, which is the same bargain the piece table makes with
-- its shapes.
local function tab_of(category)
	local leaf = tostring(category):match("([^/]+)$") or tostring(category)
	return leaf
end

local function label_of(leaf)
	return (leaf:gsub("^%l", string.upper))
end

function build.init(ctx)
	doc = ctx:LoadDocument("game/ui/build.rml")
	if not doc then
		engine.log("build: could not load game/ui/build.rml")
		return false
	end
	return true
end

function build.is_open() return open end

function build.open()
	if open or not doc then return end
	if not engine.build_recipes then return end
	open = true
	shown, shown_tabs, shown_foot, hover = nil, nil, nil, nil
	engine.sound("ui_open")
	engine.capture_mouse(false)
	build.refresh()
	doc:Show()
end

function build.close(recapture)
	if not open then return end
	open = false
	engine.sound("ui_close")
	doc:Hide()
	if recapture ~= false then engine.capture_mouse(true) end
end

-- A press beside the panel closes it.
function build.outside(event)
	if widgets.on_body(event) then build.close() end
end

function build.toggle()
	if open then build.close() else build.open() end
end

function build.set_filter(id)
	filter = id
	shown, shown_tabs = nil, nil
	build.refresh()
end

function build.hover(id)
	hover = id
end

-- A click puts that piece in the hammer's hand and gets out of the way: the
-- next thing anyone wants is the ghost, and making them close the menu
-- themselves would be a second click for nothing.
function build.pick(id)
	engine.sound("ui_click")
	engine.build_select(id)
	build.close()
end

local function cost_rml(r)
	local parts = {}
	for _, c in ipairs(r.cost) do
		local short = c.have < c.need
		parts[#parts + 1] = string.format('<span class="%s">%s x%d</span>',
			short and "short" or "ok", esc(c.name), c.need)
	end
	-- A piece that costs nothing says so, rather than showing an empty line.
	if #parts == 0 then return '<span class="ok">Free</span>' end
	return table.concat(parts, "&nbsp; ")
end

function build.refresh()
	if not doc then return end
	local list = engine.build_recipes()

	-- Tabs: "All", then every category present, in the table's own order.
	local tabs, seen = {{id = "all", label = "All"}}, {}
	for _, r in ipairs(list) do
		local leaf = tab_of(r.category)
		if not seen[leaf] then
			seen[leaf] = true
			tabs[#tabs + 1] = {id = leaf, label = label_of(leaf)}
		end
	end
	if not seen[filter] and filter ~= "all" then filter = "all" end
	local tr = {}
	for _, t in ipairs(tabs) do
		tr[#tr + 1] = string.format('<div class="tab%s" onmousedown="build.set_filter(\'%s\')">%s</div>',
			filter == t.id and " on" or "", t.id, esc(t.label))
	end
	tr = table.concat(tr)
	if tr ~= shown_tabs then
		shown_tabs = tr
		doc:GetElementById("tabs").inner_rml = tr
	end

	local tiles, n = {}, 0
	for _, r in ipairs(list) do
		if filter == "all" or tab_of(r.category) == filter then
			n = n + 1
			local cls = "tile"
			if r.selected then cls = cls .. " on" end
			if not r.can_make then cls = cls .. " off" end
			-- A piece has no icon of its own (the piece table is shapes and
			-- numbers, not art), so it borrows its first material's -- and
			-- one that costs nothing (the campfire, for now) borrows wood's,
			-- which is what it is made of.
			local icon = r.cost[1] and r.cost[1].id or "wood"
			tiles[#tiles + 1] = string.format(
				'<div class="%s" onmousedown="build.pick(\'%s\')" onmouseover="build.hover(\'%s\')">' ..
				'<img src="icon:%s"/><div class="nm">%s</div><div class="cost">%s</div></div>',
				cls, r.id, r.id, icon, esc(r.name), cost_rml(r))
		end
	end
	if n == 0 then
		tiles[#tiles + 1] = '<div class="none">Nothing to build yet. Pick things up: a piece is ' ..
			'learned once you have held everything it needs.</div>'
	end
	local rml = table.concat(tiles)
	if rml ~= shown then
		shown = rml
		doc:GetElementById("grid").inner_rml = rml
	end

	-- The footer is the row under the mouse, else the one in hand, else the
	-- keys. A blocked row says why on itself here rather than refusing
	-- silently when it is clicked.
	local show = nil
	for _, r in ipairs(list) do
		if r.id == hover then show = r break end
		if not show and r.selected then show = r end
	end
	local foot
	if show then
		local out = {"<strong>" .. esc(show.name) .. "</strong>"}
		if show.description ~= "" then out[#out + 1] = esc(show.description) end
		if not show.can_make and show.blocked ~= "" then
			out[#out + 1] = '<span class="warn">' .. esc(show.blocked) .. "</span>"
		elseif show.station ~= "" then
			out[#out + 1] = "Goes up within reach of a " .. esc((show.station:gsub("_", " "))) .. "."
		end
		foot = table.concat(out, " &nbsp; ")
	else
		foot = "Nothing in hand yet."
	end
	foot = foot .. "<br/>[click] choose &nbsp; [right] close &nbsp;&nbsp; out there: " ..
		"[wheel] turn &nbsp; [shift+wheel] change &nbsp; [Q] snap mode &nbsp; [middle] take one back"
	foot = widgets.keys(foot)
	if foot ~= shown_foot then
		shown_foot = foot
		doc:GetElementById("foot").inner_rml = foot
	end
end

function build.update()
	if not open then return end
	-- A click on no element went to the game and captured the mouse; and
	-- putting the hammer away leaves the menu with nothing to be about.
	if engine.captured() then build.close(false) return end
	local p = engine.player()
	if not p or p.hand ~= "hammer" then build.close() return end
	build.refresh()
end

return build
