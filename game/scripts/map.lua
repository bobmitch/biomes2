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

-- THE SAILING GAUGE (ADR-023), under the minimap while piloting a raft.
-- BOAT-RELATIVE: the raft's silhouette in the middle always points up, its
-- bow. The ring round it is the raft's own POLAR (engine.raft().polar, from
-- the same sail, windage and drag the raft sails by): each of 36 segments
-- lit by how fast she would settle with the wind coming from that side, at
-- this wind and this sail -- dark where the sail cannot draw, deep gold to
-- white towards the fastest, dimmed when the sail is stowed (it then shows
-- what full sail would do). The POINTER on the ring is where the wind comes
-- FROM, pointing in the way the air goes: lit while the sail is drawing,
-- grey in the dead zone or with the sail stowed. A small N on the ring is
-- north. Below: the wind, the point of sail and the tack, and the ladder.
local G_R, G_C = 60, 70          -- the ring's radius and the gauge's middle, dp
local LADDER = {"back", "stop", "row", "reef", "half", "full"}
local gauge_built, wind_shown = false, false
local seg_colour = {}
local wind_text, ladder_at = "", nil

local function lerp(a, b, t) return a + (b - a) * t end
local function seg_rgba(v, best, dead, dim)
	if dead or v <= 0.05 or best <= 0.05 then return "#1c1f25e8" end
	local t = math.max(0, math.min(1, v / best))
	local r, g, b
	if t < 0.6 then
		local u = t / 0.6
		r, g, b = lerp(0x5a, 0xe8, u), lerp(0x45, 0xb4, u), lerp(0x1a, 0x38, u)
	else
		local u = (t - 0.6) / 0.4
		r, g, b = lerp(0xe8, 0xff, u), lerp(0xb4, 0xf4, u), lerp(0x38, 0xd2, u)
	end
	return string.format("#%02x%02x%02x%s", math.floor(r + 0.5), math.floor(g + 0.5), math.floor(b + 0.5), dim and "70" or "f0")
end

-- A point on the ring at `deg` off the bow, starboard (right) positive.
local function on_ring(deg, radius)
	local a = math.rad(deg)
	return G_C + radius * math.sin(a), G_C - radius * math.cos(a)
end

local function build_gauge()
	local g = mini_doc:GetElementById("wg")
	if not g then return end
	local out = {}
	for k = 0, 35 do
		local x, y = on_ring(k * 10, G_R)
		out[#out + 1] = string.format('<div class="seg" id="ws%d" style="left: %.1fdp; top: %.1fdp; transform: rotate(%ddeg);"></div>',
			k, x - 6, y - 3.5, k * 10)
	end
	out[#out + 1] = '<img id="wg-boat" src="icon:map.raft_top"/>'
	out[#out + 1] = '<div id="wg-speed"></div>'
	out[#out + 1] = '<div id="wg-n">N</div>'
	out[#out + 1] = '<div id="wg-ptr"><img id="wg-ptr-i" src="icon:map.wind"/></div>'
	g.inner_rml = table.concat(out)
	local l = mini_doc:GetElementById("wl")
	if l then
		local o = {}
		for i, name in ipairs(LADDER) do
			o[#o + 1] = string.format('<div class="wl" id="wl%d" style="left: %ddp;">%s</div>', i, (i - 1) * 31, name)
		end
		l.inner_rml = table.concat(o)
	end
	gauge_built = true
	seg_colour, wind_text, ladder_at = {}, "", nil
end

local function update_wind()
	local panel = mini_doc and mini_doc:GetElementById("wind")
	if not panel then return end
	local r = engine.raft()
	if not r then
		if wind_shown then panel.style.display = "none"; wind_shown = false end
		return
	end
	if not wind_shown then panel.style.display = "block"; wind_shown = true end
	if not gauge_built then build_gauge() end
	-- The ring: the polar, segment by segment, touched only where it changed.
	for k = 0, 35 do
		local deg = k * 10
		local off = deg > 180 and 360 - deg or deg
		local c = seg_rgba(r.polar[k + 1] or 0, r.polar_best, off < r.dead_deg, r.polar_full)
		if seg_colour[k] ~= c then
			seg_colour[k] = c
			local e = mini_doc:GetElementById("ws" .. k)
			if e then e.style["background-color"] = c end
		end
	end
	-- The pointer: where the wind comes from, pointing in.
	local ptr = mini_doc:GetElementById("wg-ptr")
	local pimg = mini_doc:GetElementById("wg-ptr-i")
	if ptr and pimg then
		local x, y = on_ring(r.from_deg, G_R + 11)
		ptr.style.left = string.format("%.1fdp", x - 13)
		ptr.style.top = string.format("%.1fdp", y - 13)
		local a = math.rad(r.from_deg)
		pimg.style.transform = string.format("rotate(%ddeg)", math.floor(math.deg(math.atan(math.cos(a), -math.sin(a))) + 0.5))
		local drawing = r.sail_share > 0 and r.drive > 0.02 and r.wind_speed >= 0.5
		local src = drawing and "icon:map.wind" or "icon:map.wind_dead"
		if pimg:GetAttribute("src") ~= src then pimg:SetAttribute("src", src) end
	end
	local n = mini_doc:GetElementById("wg-n")
	if n then
		local x, y = on_ring(r.north_deg, G_R - 14)
		n.style.left = string.format("%.1fdp", x - 6)
		n.style.top = string.format("%.1fdp", y - 6)
	end
	local sp = mini_doc:GetElementById("wg-speed")
	if sp then
		local t = string.format("%.1f m/s", r.speed)
		if sp.inner_rml ~= t then sp.inner_rml = t end
	end
	-- The words.
	local how = r.turning ~= "" and r.turning or (r.tack ~= "" and (r.tack .. " tack") or "")
	local rel = r.wind_speed < 0.5 and "becalmed" or r.relation
	local text = string.format('Wind %.1f m/s, %s<br/>%s%s<br/><span style="color: %s;">%s</span>',
		r.wind_speed, esc(r.beaufort), esc(r.point), how ~= "" and (", " .. esc(how)) or "",
		({["with the wind"] = "#9fe39a", ["across the wind"] = "#f0d27a", ["against the wind"] = "#f08a7a"})[rel] or "#ffffffc0",
		esc(rel))
	if text ~= wind_text then
		wind_text = text
		local t = mini_doc:GetElementById("wind-txt")
		if t then t.inner_rml = text end
	end
	-- The ladder: back, stop, row, reef, half, full -- this rung lit.
	local at = r.ladder + 2
	if at ~= ladder_at then
		ladder_at = at
		for i = 1, #LADDER do
			local e = mini_doc:GetElementById("wl" .. i)
			if e then e:SetClass("wl-on", i == at) end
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
	update_wind()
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
