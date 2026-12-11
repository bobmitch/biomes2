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

function map.down(event)
	local b = tonumber(event.parameters["button"]) or 0
	if b == 0 then dragging = true end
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
