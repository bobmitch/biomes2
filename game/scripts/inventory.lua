-- The inventory (game/ui/inventory.rml): Tab opens and closes it, the game
-- keeps running behind it, and the mouse is free while it is open.
--
-- A click on a slot takes its stack (the slot lights); a click on another
-- slot puts it there -- onto a stack of the same item, or swapping. Shift +
-- click splits the taken stack in half into an empty slot. Or press, DRAG and
-- let go over a slot, by the same rules (Shift too), the worn slots included;
-- let go elsewhere on the panel, it goes back, and OUTSIDE it, it is thrown down
-- (Shift: half). What is taken follows the mouse. A right click
-- uses a slot: eats a food, equips or puts away a tool, puts on a garment.
-- 1-8 send what is under the mouse to that slot of the hotbar.
-- A CHEST open (E on one) has its slots in the crafting column's place, used just
-- as the bag's: here they are numbered from CHEST + 1. Ctrl + click sends a stack
-- across, either way.
-- What is worn has slots of its own under the bag, one a part. The rules are the
-- engine's (engine/player/survival.h); this only says which slots.
--
-- Global, because the document's inline handlers run in the global
-- environment.

local widgets = require("widgets")

inventory = {}

local doc
local open = false
local CHEST = 100       -- a chest's slot k is CHEST + k
local held = nil        -- the slot taken, 1..32 or a chest's
local held_part = nil   -- a worn part being pressed or dragged, 1..5
local press = nil       -- where the left button went down to take it; .drag once it has moved
local kDragShare = 0.1  -- of a slot's width: a hand's shake on a click is no drag
local at_x, at_y = 0, 0 -- the mouse, in pixels
local ghost             -- what the picture at the mouse shows
local hover = nil       -- the slot last under the mouse, whose item the panel describes
local under = nil       -- the slot under it NOW, or nil
local hover_part = nil  -- a worn slot last under the mouse, 1..5
local under_part = nil  -- the one under it NOW
local shown = {}        -- each slot's last content, and its classes
local PARTS = {"Head", "Chest", "Legs", "Feet", "Shield"}

local function let_go() held, held_part, press = nil, nil, nil end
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

-- The chest's own slots, as many as it has: laid out when it is opened.
local chest_shown = 0
local function chest_grid(n)
	if n == chest_shown then return end
	chest_shown = n
	local rows = {}
	for k = 1, n do
		local i = CHEST + k
		shown[i], shown["c" .. i] = nil, nil
		rows[k] = string.format(
			'<div class="islot" id="is%d" onmousedown="inventory.down(event, %d)" onmouseover="inventory.hover(%d)" onmouseout="inventory.unhover(event, %d)"></div>',
			i, i, i, i)
	end
	doc:GetElementById("chestgrid").inner_rml = table.concat(rows)
end

-- What is in slot `i`, the bag's or a chest's, or nil.
local function slot_at(i)
	if not i then return nil end
	if i <= CHEST then return engine.inventory()[i] end
	local _, slots = engine.chest()
	return slots and slots[i - CHEST]
end

function inventory.is_open() return open end

local function is_down(event, key)
	local s = event and event.parameters and event.parameters[key]
	return s == true or s == 1 or s == "1"
end
local function is_shift(event) return is_down(event, "shift_key") end
local function is_ctrl(event) return is_down(event, "ctrl_key") end

-- What is taken, onto the ground in front of them. Out of a chest it is not thrown.
local function throw_down(half)
	local s = slot_at(held)
	if s and held <= CHEST then engine.toss(held, half and math.ceil(s.count / 2) or 0) end
	let_go()
	inventory.refresh()
end

-- To the other side: out of the bag into the chest, or out of it.
local function across(i)
	local s = slot_at(i)
	if not s or s.id == "" then return end
	if i > CHEST then engine.chest_take(i - CHEST, 0) else engine.chest_put(i, 0) end
end

function inventory.take_all(event)
	if not widgets.left(event) then return end
	engine.sound("ui_click")
	let_go()
	local _, slots = engine.chest()
	for k, s in ipairs(slots or {}) do
		if s.id ~= "" and not engine.chest_take(k, 0) then break end
	end
	inventory.refresh()
end

-- Everything in the bag that the chest has some of already.
function inventory.stack_all(event)
	if not widgets.left(event) then return end
	engine.sound("ui_click")
	let_go()
	local _, slots = engine.chest()
	local has = {}
	for _, s in ipairs(slots or {}) do has[s.id] = true end
	for i, s in ipairs(engine.inventory()) do
		local it = s.id ~= "" and has[s.id] and engine.item(s.id)
		if it and it.stack > 1 then engine.chest_put(i, 0) end
	end
	inventory.refresh()
end

-- Is it a station's panel (E), or the bag opened by hand (Tab)?
function inventory.at_station()
	local _, id = engine.station()
	return (id ~= nil and id ~= "") or engine.chest() ~= nil
end

-- A press beside the panel: what was taken is thrown down, else it closes.
function inventory.outside(event)
	if not widgets.on_body(event) then return end
	if held then throw_down(is_shift(event)) else inventory.close() end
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
	let_go()
	under, under_part = nil, nil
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
	let_go()
	engine.sound("ui_close")
	engine.leave_station()
	doc:Hide()
	if hud then hud.set_hotbar_hidden(false) end
	if recapture ~= false then engine.capture_mouse(true) end
end

function inventory.toggle()
	if open then inventory.close() else inventory.open() end
end


local function mouse(event)
	at_x = tonumber(event.parameters["mouse_x"]) or at_x
	at_y = tonumber(event.parameters["mouse_y"]) or at_y
end

local function item_at(i)
	local s = slot_at(i)
	return s and s.id ~= "" and engine.item(s.id) or nil
end

-- What is held, onto slot `i`: a click there or a drag let go over it.
local function put_in(i, shift)
	if held_part then
		-- Off the body into that slot. On a garment for the same part, the two
		-- change places; else what is there goes where the garment landed.
		local it = item_at(i)
		if it and it.wear_slot == PARTS[held_part]:lower() then engine.use_slot(i) return end
		local before = engine.inventory()
		engine.take_off(held_part)
		for k, s in ipairs(engine.inventory()) do
			if s.id ~= "" and before[k].id == "" then
				if k ~= i then engine.move_slot(k, i) end
				return
			end
		end
	elseif held and held ~= i and (held > CHEST or i > CHEST) then
		-- One side of it a chest's. Half of it, rounded up, as in the bag.
		local n = shift and math.ceil(slot_at(held).count / 2) or 0
		if held <= CHEST then engine.chest_put(held, i - CHEST, n)
		elseif i <= CHEST then engine.chest_take(held - CHEST, i, n)
		else engine.chest_move(held - CHEST, i - CHEST, n) end
	elseif held and held ~= i then
		if shift then engine.split_slot(held, i) else engine.move_slot(held, i) end
	end
end

-- Onto the body: any of the worn slots will do, a garment knows its own.
local function put_on()
	local it = held and item_at(held)
	if it and it.kind == "wear" and held <= CHEST then engine.use_slot(held) else engine.sound("ui_error") end
end

function inventory.down(event, i)
	local b = event and event.parameters and tonumber(event.parameters["button"]) or 0
	mouse(event)
	engine.sound("ui_click")
	if b == 1 then
		let_go()
		if i > CHEST then across(i) else engine.use_slot(i) end
	elseif b == 0 and not held and is_ctrl(event) and engine.chest() then
		across(i)
	elseif held then
		put_in(i, is_shift(event))
		let_go()
	elseif b == 0 and item_at(i) then
		held = i
		press = {x = at_x, y = at_y}
	end
	inventory.refresh()
end

-- The mouse moving anywhere over the document.
function inventory.mouse_move(event)
	mouse(event)
	if press and not press.drag then
		local far = kDragShare * doc:GetElementById("is1").offset_width
		local dx, dy = at_x - press.x, at_y - press.y
		press.drag = dx * dx + dy * dy > far * far
	end
	inventory.draw_held()
end

-- The left button let go. Not dragged, it was a click: a stack stays taken,
-- and a worn thing comes off.
function inventory.up(event)
	if not press or tonumber(event.parameters["button"]) ~= 0 then return end
	mouse(event)
	if press.drag then
		if under then put_in(under, is_shift(event))
		elseif under_part and held then put_on()
		elseif widgets.on_body(event) then
			if held_part then engine.sound("ui_error") else throw_down(is_shift(event)) end
			let_go()
			inventory.refresh()
			return
		end
		engine.sound("ui_click")
		let_go()
	elseif held_part then
		engine.take_off(held_part)
		let_go()
	end
	press = nil
	inventory.refresh()
end

-- The picture of what is held, at the mouse. A worn thing only once dragged:
-- a click on it takes it off.
function inventory.draw_held()
	local g = doc:GetElementById("ghost")
	local rml = ""
	local s = slot_at(held)
	if s and s.id ~= "" then
		rml = string.format('<img src="icon:%s"/>', s.id) ..
			(s.count > 1 and string.format('<div class="count">%d</div>', s.count) or "")
	elseif held_part and press and press.drag then
		local id = engine.player().worn[held_part]
		if id ~= "" then rml = string.format('<img src="icon:%s"/>', id) end
	end
	if rml ~= ghost then
		ghost = rml
		g.inner_rml = rml
		g.style.display = rml ~= "" and "block" or "none"
	end
	if rml ~= "" then
		g.style.left = string.format("%dpx", at_x)
		g.style.top = string.format("%dpx", at_y)
	end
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
	if held_part then return true end      -- a garment in mid air
	local from = held or under
	if not from or from == n then return false end
	if from > CHEST then engine.chest_take(from - CHEST, n)
	elseif not engine.move_slot(from, n) then return false end
	let_go()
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
	hover_part, under_part = nil, nil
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
	elseif it.kind == "remedy" then
		r[#r + 1] = string.format('<div class="stat">Healing <span>%g</span> a second</div>', it.heal)
		r[#r + 1] = string.format('<div class="stat">Lasts <span>%s</span>, or until a blow lands</div>', hud.duration(it.duration))
		r[#r + 1] = '<p>Right click to use.</p>'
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
		if it.guard >= 0 then r[#r + 1] = string.format('<div class="stat">Guard stops <span>%d%%</span></div>', math.floor(100 * (1 - it.guard) + 0.5)) end
		local slow = (1 - it.hand_speed) * 100
		if slow > 0.05 then r[#r + 1] = string.format('<div class="stat">Run speed in hand <span>-%.3g%%</span></div>', slow) end
		r[#r + 1] = '<p>Right click (or its number on the hotbar) to equip.</p>'
	elseif it.kind == "wear" then
		if it.wear_slot == "shield" then
			r[#r + 1] = string.format('<div class="stat">Guard stops <span>%d%%</span></div>', math.floor(100 * (1 - it.guard) + 0.5))
		else
			r[#r + 1] = string.format('<div class="stat">Worn on the <span>%s</span></div>', esc(it.wear_slot))
			r[#r + 1] = string.format('<div class="stat">Armour <span>+%.3g</span></div>', it.armor)
			r[#r + 1] = string.format('<div class="stat">Poise <span>+%g</span></div>', it.poise)
		end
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
local last_worn
local function worn_refresh(p)
	if not p then return end
	local r = {}
	for k, name in ipairs(PARTS) do
		local id = p.worn[k]
		r[k] = string.format('<div class="part"><div class="box" id="wp%d" onmousedown="inventory.worn_down(event, %d)" onmouseover="inventory.hover_worn(%d)" onmouseout="inventory.unhover_worn(event, %d)">%s</div><div class="name">%s</div></div>',
			k, k, k, k, id ~= "" and string.format('<img src="icon:%s"/>', id) .. hud.condition_rml(p.worn_condition[k], 42) or "", name)
	end
	local rml = table.concat(r)
	if rml == last_worn then return end
	last_worn = rml
	doc:GetElementById("wornrow").inner_rml = rml
end

function inventory.worn_down(event, k)
	mouse(event)
	engine.sound("ui_click")
	if held then
		put_on()
		let_go()
	elseif tonumber(event.parameters["button"]) == 0 then
		if engine.player().worn[k] ~= "" then
			held_part = k
			press = {x = at_x, y = at_y}
		end
	else
		let_go()
		engine.take_off(k)
	end
	inventory.refresh()
end

function inventory.hover_worn(k)
	hover, under = nil, nil
	hover_part, under_part = k, k
	craft.hover(nil)
end

function inventory.unhover_worn(event, k)
	if under_part == k and event.target_element.id == "wp" .. k then under_part = nil end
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
	local chest, stored = engine.chest()
	chest_grid(stored and #stored or 0)
	doc:GetElementById("panel"):SetClass("chest", chest ~= nil)
	if chest then
		local t = doc:GetElementById("chesttitle")
		if t.inner_rml ~= esc(chest) then t.inner_rml = esc(chest) end
	end
	local h = slot_at(held)
	if held and (not h or h.id == "") then let_go() end   -- used up, crafted away, or somebody else's now
	local all = {}
	for i = 1, 32 do all[i] = i end
	for k = 1, chest_shown do all[#all + 1] = CHEST + k end
	for _, i in ipairs(all) do
		local s = i <= CHEST and inv[i] or stored[i - CHEST]
		local inner = ""
		if i <= 8 then inner = string.format('<div class="key">%d</div>', i) end
		if s and s.id ~= "" then
			inner = inner .. string.format('<img src="icon:%s"/>', s.id)
			if s.count > 1 then inner = inner .. string.format('<div class="count">%d</div>', s.count) end
			inner = inner .. hud.condition_rml(s.condition, 42)
		end
		-- The content alone rebuilds it: rebuilt for a class, the picture under a
		-- press was gone, and the button let go over nothing.
		local el
		if shown[i] ~= inner then
			shown[i] = inner
			el = doc:GetElementById("is" .. i)
			el.inner_rml = inner
		end
		local cls = (eq == i and "e" or "") .. (held == i and "h" or "")
		if shown["c" .. i] ~= cls then
			shown["c" .. i] = cls
			el = el or doc:GetElementById("is" .. i)
			el:SetClass("equipped", eq == i)
			el:SetClass("held", held == i)
		end
	end
	if p and p.look then doc:GetElementById("headgear"):SetClass("on", p.look[1] ~= "-") end
	worn_refresh(p)
	load_refresh(p)
	inventory.draw_held()
	craft.refresh()
	local k = inventory.at_station() and "E" or "Tab"
	local ck = doc:GetElementById("closekey")
	if ck.inner_rml ~= k then ck.inner_rml = k end
	-- A recipe under the mouse wins the info panel; otherwise the slot.
	local rml = craft.info_rml()
	local on = hover_part and not held and p and p.worn[hover_part]
	if not rml then rml = info_rml(on and on ~= "" and {id = on, count = 1, condition = p.worn_condition[hover_part]} or slot_at(held or hover)) end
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
