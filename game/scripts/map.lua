-- The full map (M, game/ui/map.rml). docs/adr-016-map-and-minimap.md.
--
-- The engine draws the painted image and the player into the whole target;
-- this decides whether it is shown, where it is centred and how far it is
-- zoomed, and handles the mouse. The map is north-up and FOLLOWS THE 3D
-- VIEW: world +x is on the right (engine/map/map_view.h). engine.map_to_world
-- and map_to_screen are the arithmetic for it; the two lines below that pan
-- and zoom are its inverse, and say so.
--
-- The game does not pause behind it (Valheim's choice): the mouse is
-- released, as the inventory releases it.
--
-- Global, because the document's inline handlers run in the global
-- environment.

map = {}

local doc
local mini_doc
local mini_shown = false
local mini_span = nil      -- index into engine.map().spans; nil until the map says
local open = false
local follow = true         -- the centre follows the player until they pan
local cx, cz = 0, 0         -- the world point at the middle of the screen
local mpp = 6               -- metres per pixel
local MIN_MPP = 0.75        -- past ~10 m texels that is only blur
local mouse_x, mouse_y = nil, nil
local dragging = false

local function esc(s)
	return (tostring(s):gsub("&", "&amp;"):gsub("<", "&lt;"):gsub(">", "&gt;"))
end

local function set(id, text)
	local e = doc and doc:GetElementById(id)
	if e and e.inner_rml ~= text then e.inner_rml = text end
end

-- A distance and a bearing from the spawn -- what a player can use. In the
-- MAP's frame: north up (-z), east right (+x) -- the view's handedness,
-- which the sky's sunrise agrees with since 2026-12-10 (sky.cpp).
local function from_spawn(m, x, z)
	local east, north = (x - m.spawn_x), -(z - m.spawn_z)
	local d = math.sqrt(east * east + north * north)
	if d < 10 then return "at the start" end
	local deg = math.deg(math.atan(east, north)) % 360
	local names = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"}
	local name = names[math.floor((deg + 22.5) / 45) % 8 + 1]
	local dist = d >= 1000 and string.format("%.1f km", d / 1000) or string.format("%d m", math.floor(d + 0.5))
	return string.format("%s %s of the start", dist, name)
end

local function max_mpp(m)
	-- The whole disc fits the shorter side, with a margin.
	local side = math.max(1, math.min(m.width, m.height))
	return 2.2 * m.radius / side
end

local function show(m)
	mpp = math.max(MIN_MPP, math.min(max_mpp(m), mpp))
	engine.map_show{cx = cx, cz = cz, mpp = mpp}
end

function map.init(ctx)
	doc = ctx:LoadDocument("game/ui/map.rml")
	if not doc then
		engine.log("map: could not load game/ui/map.rml")
		return false
	end
	mini_doc = ctx:LoadDocument("game/ui/minimap.rml")
	if not mini_doc then engine.log("map: could not load game/ui/minimap.rml") end
	return true
end

-- The minimap's zoom: numpad + closer, - further (map.json's steps).
function map.mini_zoom(d)
	local m = engine.map()
	local n = #m.spans
	if n == 0 then return end
	mini_span = math.max(1, math.min(n, (mini_span or m.span) - d))
end

-- MARKS (ADR-016 phase 4). engine.map_marks() is this character's marks in
-- this world; each is an element placed every frame through the engine's
-- own arithmetic (map_to_screen), so the icons can never disagree with the
-- map under them. The element set is rebuilt only when the marks change.
local function marks_key(list)
	local t = {}
	for _, m in ipairs(list) do t[#t + 1] = m.id .. m.kind end
	return table.concat(t, ",")
end

local function place(e, x, y)
	if not e then return end
	local w, h = e.offset_width, e.offset_height
	e.style.left = string.format("%dpx", math.floor(x - w / 2 + 0.5))
	e.style.top = string.format("%dpx", math.floor(y - h / 2 + 0.5))
end

local full_key, mini_key = nil, nil

local function update_full_marks(list)
	local box = doc and doc:GetElementById("marks")
	if not box then return end
	local key = marks_key(list)
	if key ~= full_key then
		full_key = key
		local out = {}
		for _, m in ipairs(list) do
			out[#out + 1] = string.format('<div class="mk" id="mk%d"><img src="icon:map.%s"/><span>%s</span></div>',
				m.id, m.kind, esc(m.label))
		end
		box.inner_rml = table.concat(out)
	end
	for _, m in ipairs(list) do
		local x, y = engine.map_to_screen(m.x, m.z)
		place(doc:GetElementById("mk" .. m.id), x, y)
	end
end

-- On the minimap: inside its rect an icon; outside it a PIP on the edge,
-- turned to point at the mark, so a tablet's reveal shows the way without
-- opening the map.
local function update_mini_marks(list, e)
	local box = mini_doc and mini_doc:GetElementById("mm")
	if not box then return end
	local key = marks_key(list)
	if key ~= mini_key then
		mini_key = key
		local out = {}
		for _, m in ipairs(list) do
			out[#out + 1] = string.format('<div class="mm-mk" id="mm%d"><img id="mmi%d" src="icon:map.%s"/></div>',
				m.id, m.id, m.kind)
		end
		box.inner_rml = table.concat(out)
	end
	local x0, y0 = e.offset_left + e.client_left, e.offset_top + e.client_top
	local w, h = e.client_width, e.client_height
	local cx, cy = w / 2, h / 2
	local pad = 8
	for _, m in ipairs(list) do
		local sx, sy = engine.map_to_screen(m.x, m.z, "mini")
		local lx, ly = sx - x0, sy - y0      -- in the frame's client box
		local el = mini_doc:GetElementById("mm" .. m.id)
		local img = mini_doc:GetElementById("mmi" .. m.id)
		if el and img then
			local inside = lx >= pad and lx <= w - pad and ly >= pad and ly <= h - pad
			if inside then
				if img:GetAttribute("src") ~= "icon:map." .. m.kind then img:SetAttribute("src", "icon:map." .. m.kind) end
				img.style.transform = "none"
				place(el, lx, ly)
			else
				-- Clamp along the ray from the middle to the mark.
				local dx, dy = lx - cx, ly - cy
				local s = math.min((cx - pad) / math.max(math.abs(dx), 1e-3), (cy - pad) / math.max(math.abs(dy), 1e-3))
				if img:GetAttribute("src") ~= "icon:map.pip" then img:SetAttribute("src", "icon:map.pip") end
				img.style.transform = string.format("rotate(%ddeg)", math.floor(math.deg(math.atan(dy, dx)) + 0.5))
				place(el, cx + dx * s, cy + dy * s)
			end
		end
	end
end

local function hide_mini()
	if mini_shown then
		mini_shown = false
		if mini_doc then mini_doc:Hide() end
	end
	engine.map_mini(nil)
end

-- The minimap: north-up like the full map, centred on the player, its
-- rect the frame's client box in minimap.rml. `show` is false whenever
-- anything covers the HUD (the full map, the inventory, a menu).
local function update_mini(show)
	local m = engine.map()
	if not show or not mini_doc or not m.ready then
		hide_mini()
		return
	end
	if not mini_shown then
		mini_shown = true
		mini_doc:Show()
	end
	local e = mini_doc:GetElementById("mm")
	if not e or e.client_width <= 0 then return end
	local spans = m.spans
	mini_span = mini_span or m.span
	local span = spans[mini_span] or 300
	engine.map_mini{
		x = e.offset_left + e.client_left, y = e.offset_top + e.client_top,
		w = e.client_width, h = e.client_height,
		cx = m.x, cz = m.z, mpp = span / e.client_width,
	}
	update_mini_marks(engine.map_marks(), e)
end

function map.is_open() return open end

function map.open()
	if open or not doc then return end
	open = true
	follow = true
	dragging = false
	engine.capture_mouse(false)
	doc:Show()
	map.update()
end

function map.close(recapture)
	if not open then return end
	open = false
	dragging = false
	engine.map_show(nil)
	doc:Hide()
	if recapture ~= false then engine.capture_mouse(true) end
end

function map.toggle()
	if open then map.close() else map.open() end
end

function map.centre()
	follow = true
	map.update()
end

-- Zoom about the cursor: the world point under it stays under it.
function map.wheel(event)
	if not open then return end
	local m = engine.map()
	if not m.ready then return end
	local dy = tonumber(event.parameters["wheel_delta_y"]) or 0
	if dy == 0 then return end
	local px, py = mouse_x or m.width / 2, mouse_y or m.height / 2
	local wx, wz = engine.map_to_world(px, py)
	mpp = math.max(MIN_MPP, math.min(max_mpp(m), mpp * (1.25 ^ dy)))
	cx = wx - (px - m.width / 2) * mpp
	cz = wz - (py - m.height / 2) * mpp
	follow = false
	show(m)
end

-- Right click: a pin of the player's own where the cursor is, or -- on one
-- of their own pins -- it goes. A script's mark (a tablet's reveal) and the
-- engine's (where they fell) are not theirs to remove.
function map.right_click(px, py)
	for _, m in ipairs(engine.map_marks()) do
		if m.mine then
			local x, y = engine.map_to_screen(m.x, m.z)
			if (x - px) ^ 2 + (y - py) ^ 2 < 14 * 14 then
				engine.map_unpin(m.id)
				return "unpinned", m.id
			end
		end
	end
	local wx, wz = engine.map_to_world(px, py)
	return "pinned", engine.map_pin(wx, wz)
end

function map.down(event)
	local b = tonumber(event.parameters["button"]) or 0
	if b == 0 then dragging = true end
	if b == 1 and open and engine.map().ready then
		local x = tonumber(event.parameters["mouse_x"]) or mouse_x
		local y = tonumber(event.parameters["mouse_y"]) or mouse_y
		if x and y then map.right_click(x, y) end
	end
end

function map.move(event)
	local x = tonumber(event.parameters["mouse_x"])
	local y = tonumber(event.parameters["mouse_y"])
	if not x or not y then return end
	if dragging and mouse_x then
		-- The map follows the hand: a world point under the cursor stays
		-- under it (map_view.h: px falls as cx grows, and so does py with cz).
		cx = cx - (x - mouse_x) * mpp
		cz = cz - (y - mouse_y) * mpp
		follow = false
	end
	mouse_x, mouse_y = x, y
end

function map.up(event)
	dragging = false
end

function map.update(show_mini)
	update_mini(show_mini and not open)
	if not open then return end
	local m = engine.map()
	if not m.ready then
		set("where", "Drawing the map...")
		engine.map_show(nil)
		return
	end
	if follow then cx, cz = m.x, m.z end
	show(m)
	update_full_marks(engine.map_marks())
	local here = "You: " .. esc(from_spawn(m, m.x, m.z))
	if mouse_x then
		local wx, wz = engine.map_to_world(mouse_x, mouse_y)
		here = here .. " &#160;&#183;&#160; Cursor: " .. esc(from_spawn(m, wx, wz))
	end
	set("where", here)
	-- A scale bar's worth: what 100 pixels is.
	local s = mpp * 100
	set("scale", s >= 1000 and string.format("100 px = %.1f km", s / 1000) or
		string.format("100 px = %d m", math.floor(s + 0.5)))
end
