-- The inventory (game/ui/inventory.rml): Tab opens and closes it, the game
-- keeps running behind it, and the mouse is free while it is open.
--
-- A click on a slot takes its stack (the slot lights); a click on another
-- slot puts it there -- onto a stack of the same item, or swapping. Shift +
-- click splits the taken stack in half into an empty slot. A right click
-- uses a slot: eats a food, equips or puts away a tool, puts on a garment.
-- 1-8 send what is under the mouse to that slot of the hotbar.
-- What is worn has slots of its own under the bag, one a part. The rules are the
-- engine's (engine/player/survival.h); this only says which slots.
--
-- Global, because the document's inline handlers run in the global
-- environment.

local widgets = require("widgets")

inventory = {}

local doc
local open = false
local held = nil        -- the slot taken, 1..32
local hover = nil       -- the slot last under the mouse, whose item the panel describes
local under = nil       -- the slot under it NOW, or nil
local hover_part = nil  -- a worn slot under the mouse, 1..4
local shown = {}        -- each slot's last content
local last_info

local function esc(s)
	return (tostring(s):gsub("&", "&amp;"):gsub("<", "&lt;"):gsub(">", "&gt;"))
end

function inventory.init(ctx)
	doc = ctx:LoadDocument("game/ui/inventory.rml")
	if not doc then
		engine.log("inventory: could not load game/ui/inventory.rml")
		return false
	end
	local rows = {}
	for i = 1, 32 do
		rows[#rows + 1] = string.format(
			'<div class="islot%s" id="is%d" onmousedown="inventory.down(event, %d)" onmouseover="inventory.hover(%d)" onmouseout="inventory.unhover(event, %d)"></div>',
			i <= 8 and " hot" or "", i, i, i, i)
		if i == 8 then rows[#rows + 1] = '<div id="gap"></div>' end
	end
	doc:GetElementById("grid").inner_rml = table.concat(rows)
	craft.init(doc)
	return true
end

function inventory.is_open() return open end

-- Is it a station's panel (E), or the bag opened by hand (Tab)?
function inventory.at_station()
	local _, id = engine.station()
	return id ~= nil and id ~= ""
end

-- A press beside the panel: what was taken goes back, else it closes.
function inventory.outside(event)
	if not widgets.on_body(event) then return end
	if held then held = nil inventory.refresh() else inventory.close() end
end

-- Tab opens it with the HANDS: whatever station was being used is left, so
-- the crafting column offers what is made by hand and says where the rest is
-- made. E on a station opens it on that station (open_station): what is made
-- AT it, which nothing else can make.
function inventory.open()
	if open or not doc then return end
	engine.leave_station()
	inventory.show()
end

function inventory.open_station()
	if not doc then return end
	if open then shown = {} last_info = nil craft.init(doc) inventory.refresh() return end
	inventory.show()
end

function inventory.show()
	if open or not doc then return end
	open = true
	held = nil
	under = nil
	shown = {}
	last_info = nil
	engine.sound("ui_open")
	engine.capture_mouse(false)
	if hud then hud.set_hotbar_hidden(true) end
	inventory.refresh()
	doc:Show()
end

function inventory.close(recapture)
	if not open then return end
	open = false
	held = nil
	engine.sound("ui_close")
	engine.leave_station()
	doc:Hide()
	if hud then hud.set_hotbar_hidden(false) end
	if recapture ~= false then engine.capture_mouse(true) end
end

function inventory.toggle()
	if open then inventory.close() else inventory.open() end
end

local function is_shift(event)
	local s = event and event.parameters and event.parameters["shift_key"]
	return s == true or s == 1 or s == "1"
end

function inventory.down(event, i)
	local b = event and event.parameters and tonumber(event.parameters["button"]) or 0
	engine.sound("ui_click")
	if b == 1 then
		held = nil
		engine.use_slot(i)
	elseif held == nil then
		local s = engine.inventory()[i]
		if s and s.id ~= "" then held = i end
	elseif held == i then
		held = nil
	else
		if is_shift(event) then
			engine.split_slot(held, i)
		else
			engine.move_slot(held, i)
		end
		held = nil
	end
	inventory.refresh()
end

-- Headgear hidden is still worn: only its look goes (engine.set_look).
function inventory.toggle_headgear()
	local p = engine.player()
	if not p then return end
	engine.sound("ui_click")
	engine.set_look(1, p.look[1] == "-" and "" or "-")
	inventory.refresh()
end

-- 1-8 with the bag open: the stack taken, else the one under the mouse, goes to
-- that hotbar slot, changing places with what is there. False with neither, or
-- on that very slot: the key then uses it, as it does in play.
function inventory.assign(n)
	local from = held or under
	if not from or from == n then return false end
	if not engine.move_slot(from, n) then return false end
	held = nil
	engine.sound("ui_click")
	inventory.refresh()
	return true
end

-- Leaving the slot, not the picture in it (whose mouseout bubbles up here).
function inventory.unhover(event, i)
	if under == i and event.target_element.id == "is" .. i then under = nil end
end

function inventory.hover(i)
	hover = i
	under = i
	hover_part = nil
	craft.hover(nil)      -- the mouse left the craft list
end

local function info_rml(s)
	if not s or s.id == "" then return "" end
	local it = engine.item(s.id)
	if not it then return "" end
	local r = {"<h2>" .. esc(it.name) .. "</h2>"}
	if it.description ~= "" then r[#r + 1] = "<p>" .. esc(it.description) .. "</p>" end
	if it.kind == "food" then
		r[#r + 1] = string.format('<div class="stat">Health <span>+%d</span></div>', it.health)
		r[#r + 1] = string.format('<div class="stat">Stamina <span>+%d</span></div>', it.stamina)
		r[#r + 1] = string.format('<div class="stat">Healing <span>%g</span> / tick</div>', it.regen)
		r[#r + 1] = string.format('<div class="stat">Lasts <span>%s</span></div>', hud.duration(it.duration))
		r[#r + 1] = '<p>Right click to eat.</p>'
	elseif it.kind == "tool" then
		if it.damage > 0 then
			-- What it does as worn as it is.
			local k = s.strength or 1
			r[#r + 1] = string.format('<div class="stat">Damage <span>%.3g</span> &nbsp; reach <span>%.1f m</span></div>',
				it.damage * k, it.reach)
			r[#r + 1] = string.format('<div class="stat">Type <span>%s</span></div>', esc(it.types))
			if it.builds ~= "" then r[#r + 1] = string.format('<div class="stat">Builds <span>%s</span></div>', esc(it.builds)) end
			if it.wood_damage > 0 and it.wood_damage ~= it.damage then
				r[#r + 1] = string.format('<div class="stat">Against wood <span>%.3g</span></div>', it.wood_damage * k)
			end
			if it.poise > 0 then
				r[#r + 1] = string.format('<div class="stat">Breaks poise by <span>%g</span></div>', it.poise)
			end
		end
		local slow = (1 - it.hand_speed) * 100
		if slow > 0.05 then r[#r + 1] = string.format('<div class="stat">Run speed in hand <span>-%.3g%%</span></div>', slow) end
		r[#r + 1] = '<p>Right click (or its number on the hotbar) to equip.</p>'
	elseif it.kind == "wear" then
		r[#r + 1] = string.format('<div class="stat">Worn on the <span>%s</span></div>', esc(it.wear_slot))
		r[#r + 1] = string.format('<div class="stat">Armour <span>+%.3g</span></div>', it.armor)
		r[#r + 1] = string.format('<div class="stat">Poise <span>+%g</span></div>', it.poise)
		if it.takes ~= "" then r[#r + 1] = string.format('<div class="stat">Damage taken <span>%s</span></div>', esc(it.takes)) end
		r[#r + 1] = string.format('<div class="stat">Weight <span>%.1f kg</span></div>', it.weight)
		if it.noise > 0 then r[#r + 1] = string.format('<div class="stat">Noise <span>+%g dB</span></div>', it.noise) end
		r[#r + 1] = '<p>Right click to put it on. Worn, a click takes it off.</p>'
	end
	if it.wears then
		local c = s.condition or 1
		r[#r + 1] = c <= 0 and '<div class="stat">Condition <span>broken</span></div>'
			or string.format('<div class="stat">Condition <span>%d%%</span></div>', math.max(1, math.floor(100 * c + 0.5)))
		if c < 1 and it.mends ~= "" then
			r[#r + 1] = string.format('<p>Mended with %s at a %s.</p>', esc(it.mends:lower()), esc((it.mends_at:gsub("_", " "))))
		end
	end
	if it.stack > 1 then r[#r + 1] = string.format('<div class="stat">Stack <span>%d / %d</span></div>', s.count, it.stack) end
	return table.concat(r)
end

-- What is worn: a slot a part, apart from the bag. A garment taken from the bag
-- goes on with a click there; with nothing taken, a click takes off what is worn.
local PARTS = {"Head", "Chest", "Legs", "Feet"}
local last_worn
local function worn_refresh(p)
	if not p then return end
	local r = {}
	for k, name in ipairs(PARTS) do
		local id = p.worn[k]
		r[k] = string.format('<div class="part"><div class="box" onmousedown="inventory.worn_down(%d)" onmouseover="inventory.hover_worn(%d)">%s</div><div class="name">%s</div></div>',
			k, k, id ~= "" and string.format('<img src="icon:%s"/>', id) .. hud.condition_rml(p.worn_condition[k], 42) or "", name)
	end
	local rml = table.concat(r)
	if rml == last_worn then return end
	last_worn = rml
	doc:GetElementById("wornrow").inner_rml = rml
end

function inventory.worn_down(k)
	engine.sound("ui_click")
	if held then
		local s = engine.inventory()[held]
		local it = s and s.id ~= "" and engine.item(s.id)
		if it and it.wear_slot == PARTS[k]:lower() then engine.use_slot(held) end
		held = nil
	else
		engine.take_off(k)
	end
	inventory.refresh()
end

function inventory.hover_worn(k)
	hover = nil
	hover_part = k
	craft.hover(nil)
end

-- The weight worn against the lines where a heavier load begins, and the load.
local last_load
local function load_refresh(p)
	if not p or #p.load_lines == 0 then return end
	local key = p.load .. p.weight .. ":" .. table.concat(p.load_lines, ",")   -- F12 moves the lines
	if key == last_load then return end
	last_load = key
	local full = math.max(p.load_lines[#p.load_lines] * 1.5, p.weight)
	local r = {string.format('<div class="fill" style="width: %.1f%%;"></div>', 100 * p.weight / full)}
	for _, kg in ipairs(p.load_lines) do
		r[#r + 1] = string.format('<div class="line" style="left: %.1f%%;"></div>', 100 * kg / full)
	end
	doc:GetElementById("loadbar").inner_rml = table.concat(r)
	doc:GetElementById("loadtext").inner_rml = string.format("%.1f kg worn: <span>%s load</span>", p.weight, esc(p.load))
end

function inventory.refresh()
	if not doc then return end
	local inv = engine.inventory()
	local p = engine.player()
	local eq = p and p.equipped or 0
	for i = 1, 32 do
		local s = inv[i]
		local inner = ""
		if i <= 8 then inner = string.format('<div class="key">%d</div>', i) end
		if s and s.id ~= "" then
			inner = inner .. string.format('<img src="icon:%s"/>', s.id)
			if s.count > 1 then inner = inner .. string.format('<div class="count">%d</div>', s.count) end
			inner = inner .. hud.condition_rml(s.condition, 42)
		end
		local key = inner .. (eq == i and "e" or "") .. (held == i and "h" or "")
		if shown[i] ~= key then
			shown[i] = key
			local el = doc:GetElementById("is" .. i)
			el.inner_rml = inner
			el:SetClass("equipped", eq == i)
			el:SetClass("held", held == i)
		end
	end
	if p and p.look then doc:GetElementById("headgear"):SetClass("on", p.look[1] ~= "-") end
	worn_refresh(p)
	load_refresh(p)
	craft.refresh()
	local k = inventory.at_station() and "E" or "Tab"
	local ck = doc:GetElementById("closekey")
	if ck.inner_rml ~= k then ck.inner_rml = k end
	-- A recipe under the mouse wins the info panel; otherwise the slot.
	local rml = craft.info_rml()
	local on = hover_part and not held and p and p.worn[hover_part]
	if not rml then rml = info_rml(on and on ~= "" and {id = on, count = 1, condition = p.worn_condition[hover_part]} or inv[held or hover or 0]) end
	if rml == "" then
		-- With nothing under the mouse: what they are wearing adds up to.
		rml = '<p>Nothing here.</p>'
		if p then
			rml = rml .. string.format('<div class="stat">Armour <span>%.4g</span></div>', p.armor) ..
				string.format('<div class="stat">Poise <span>%g</span></div>', p.poise_max)
		end
	end
	if rml ~= last_info then
		last_info = rml
		doc:GetElementById("info").inner_rml = rml
	end
end

function inventory.update()
	if not open then return end
	-- A click on no element went to the game and captured the mouse: the
	-- player went back to the world, so the inventory goes.
	if engine.captured() then inventory.close(false) return end
	inventory.refresh()
end

return inventory
