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
-- map under them. EACH MARK KEEPS ITS OWN ELEMENT and only what changed in it
-- is touched: rebuilding them all for a letter typed in one name made every
-- other one flicker. `have` is the elements a document holds, by mark id.
local function sync_marks(d, box, have, list, prefix, inner)
	local live = {}
	for _, m in ipairs(list) do
		live[m.id] = true
		if not have[m.id] then
			local e = box:AppendChild(d:CreateElement("div"))
			e:SetAttribute("id", prefix .. m.id)
			e:SetClass(prefix, true)
			if m.kind == "ping" then e:SetClass("ping", true) end
			e.inner_rml = inner(m)
			have[m.id] = {}
		end
	end
	for id in pairs(have) do
		if not live[id] then
			local e = d:GetElementById(prefix .. id)
			if e then box:RemoveChild(e) end
			have[id] = nil
		end
	end
end

-- What is drawn: the character's marks, the friends there are, and over them what any of
-- them, or this player, has pointed out.
local function shown_marks()
	local list = engine.map_marks()
	for _, f in ipairs(engine.friends()) do
		list[#list + 1] = {id = "friend" .. f.id, x = f.x, z = f.z, label = f.name, kind = "friend", turn = f.turn}
	end
	for _, p in ipairs(ping.all()) do
		list[#list + 1] = {id = p.player == 0 and "ping" or "ping" .. p.player, x = p.x, z = p.z, label = p.name, kind = "ping"}
	end
	return list
end

-- The way it faces, for one that faces a way.
local function turned(img, h, m)
	local t = m.turn and string.format("rotate(%ddeg)", math.floor(m.turn + 0.5)) or "none"
	if h.turn ~= t then h.turn = t; img.style.transform = t end
end

-- "Friends see you", over the map while there are any: theirs to say, and kept.
function map.seen()
	engine.set("on_map", engine.get("on_map") > 0.5 and 0 or 1)
	local settings = require("settings")
	settings.save(settings.capture(require("widgets")))
end
local function update_seen()
	local e = doc:GetElementById("seen")
	local some = #engine.company().people > 1 or #engine.friends() > 0
	e.style.display = some and "inline-block" or "none"
	set("seen", engine.get("on_map") > 0.5 and "Friends see you" or "Friends do not see you")
end

-- Centred on the point by the style's own negative margins, so an element is
-- in its place from its first frame, before it has been laid out.
local function place(e, x, y)
	if not e then return end
	e.style.left = string.format("%dpx", math.floor(x + 0.5))
	e.style.top = string.format("%dpx", math.floor(y + 0.5))
end

local full_have, mini_have = {}, {}

local function update_full_marks(list)
	local box = doc and doc:GetElementById("marks")
	if not box then return end
	sync_marks(doc, box, full_have, list, "mk", function(m)
		return string.format('<img id="mki%s"/><div class="name" id="mkn%s"></div>', m.id, m.id)
	end)
	for _, m in ipairs(list) do
		local h = full_have[m.id]
		if h.kind ~= m.kind then
			h.kind = m.kind
			doc:GetElementById("mki" .. m.id):SetAttribute("src", "icon:map." .. m.kind)
		end
		if h.label ~= m.label then
			h.label = m.label
			set("mkn" .. m.id, m.label ~= "" and "<span>" .. esc(m.label) .. "</span>" or "")
		end
	end
	for _, m in ipairs(list) do
		local x, y = engine.map_to_screen(m.x, m.z)
		place(doc:GetElementById("mk" .. m.id), x, y)
		turned(doc:GetElementById("mki" .. m.id), full_have[m.id], m)
	end
end

-- On the minimap: inside its rect an icon; outside it a PIP on the edge,
-- turned to point at the mark, so a tablet's reveal shows the way without
-- opening the map.
local function update_mini_marks(list, e)
	local box = mini_doc and mini_doc:GetElementById("mm")
	if not box then return end
	sync_marks(mini_doc, box, mini_have, list, "mm-mk", function(m)
		return string.format('<img id="mmi%s" src="icon:map.%s"/>', m.id, m.kind)
	end)
	local x0, y0 = e.offset_left + e.client_left, e.offset_top + e.client_top
	local w, h = e.client_width, e.client_height
	local cx, cy = w / 2, h / 2
	local pad = 8
	for _, m in ipairs(list) do
		local sx, sy = engine.map_to_screen(m.x, m.z, "mini")
		local lx, ly = sx - x0, sy - y0      -- in the frame's client box
		local el = mini_doc:GetElementById("mm-mk" .. m.id)
		local img = mini_doc:GetElementById("mmi" .. m.id)
		if el and img then
			local inside = lx >= pad and lx <= w - pad and ly >= pad and ly <= h - pad
			if inside then
				if img:GetAttribute("src") ~= "icon:map." .. m.kind then img:SetAttribute("src", "icon:map." .. m.kind) end
				turned(img, mini_have[m.id], m)
				place(el, lx, ly)
			else
				-- Clamp along the ray from the middle to the mark.
				local dx, dy = lx - cx, ly - cy
				local s = math.min((cx - pad) / math.max(math.abs(dx), 1e-3), (cy - pad) / math.max(math.abs(dy), 1e-3))
				local pip = m.kind == "ping" and "icon:map.ping_pip" or m.kind == "friend" and "icon:map.friend_pip" or "icon:map.pip"
				if img:GetAttribute("src") ~= pip then img:SetAttribute("src", pip) end
				turned(img, mini_have[m.id], {turn = math.deg(math.atan(dy, dx))})
				place(el, cx + dx * s, cy + dy * s)
			end
		end
	end
end

-- THE SAILING GAUGE (ADR-023), under the minimap while piloting any vessel.
-- BOW UP, as the camera sits behind her: the notch at the top is where she
-- points. The DIAL TURNS WITH THE WIND, and every point of its ring is a
-- HEADING she could steer: bright and thick where she would sail fastest,
-- thin and dull where she would be slow, dark red in the no-go zone either
-- side of the wind's eye, where the arrow stands blowing in. So: steer to
-- bring the bright part up under the notch. Turning her, or the wind
-- shifting, turns the dial.
-- The ring is the vessel's own speed map (engine.raft().polar), stretched
-- between her slowest and her fastest heading so it reads alike for a raft
-- and a ship; the percentage under it is the true figure. Dimmed with the
-- sail stowed, when it shows what full sail would do.
-- In the middle, her own plan and proportions (a pieces.json vessel's
-- gauge_icon), with the yard over it braced as the real one is.
local G_R, G_C = 60, 70          -- the ring's radius and the dial's middle, dp
local SEGS, SEG_DEG = 72, 5
local LADDER = {"back", "stop", "row", "reef", "half", "full"}
local gauge_for, wind_shown = nil, false   -- the vessel the dial was built for
local shown = {}                 -- what each element last had: touched only on a change

local function put(id, key, value, apply)
	local k = id .. key
	if shown[k] == value then return end
	local e = mini_doc:GetElementById(id)
	if e then apply(e, value); shown[k] = value end
end
local function put_text(id, s) put(id, "t", s, function(e, v) e.inner_rml = v end) end
local function put_turn(id, deg)
	put(id, "r", string.format("rotate(%.1fdeg)", deg), function(e, v) e.style.transform = v end)
end

-- How good a heading is, 0 the slowest she sails at to 1 the fastest; nil
-- where the sail cannot draw.
local function worth(r, off)
	if off < r.dead_deg then return nil end
	local v = r.polar[math.floor(off / SEG_DEG + 0.5) + 1] or 0
	return math.max(0, math.min(1, (v - r.polar_worst) / math.max(0.01, r.polar_best - r.polar_worst)))
end

local function lerp(a, b, t) return a + (b - a) * t end
local function seg_rgba(t, dim)
	if not t then return dim and "#4a2422" or "#8a302a" end
	local r, g, b
	if t < 0.6 then
		local u = t / 0.6
		r, g, b = lerp(0x7a, 0xe8, u), lerp(0x5c, 0xb4, u), lerp(0x20, 0x38, u)
	else
		local u = (t - 0.6) / 0.4
		r, g, b = lerp(0xe8, 0xff, u), lerp(0xb4, 0xf4, u), lerp(0x38, 0xd2, u)
	end
	-- Opaque, dimmed by colour: the segments overlap, and a see-through one
	-- draws every seam twice.
	local k = dim and 0.45 or 1
	return string.format("#%02x%02x%02x", math.floor(r * k + 0.5), math.floor(g * k + 0.5), math.floor(b * k + 0.5))
end

-- A point on the ring at `deg` off its top, clockwise (starboard).
local function on_ring(deg, radius)
	local a = math.rad(deg)
	return G_C + radius * math.sin(a), G_C - radius * math.cos(a)
end

local function image(id, icon, x, y, w, h)
	return string.format('<img id="%s" src="icon:map.%s" style="position: absolute; left: %.1fdp; top: %.1fdp; width: %.1fdp; height: %.1fdp;"/>',
		id, icon, x - w / 2, y - h / 2, w, h)
end

local function build_gauge(r)
	local g, l = mini_doc:GetElementById("wg"), mini_doc:GetElementById("wl")
	if not g or not l then return end
	-- The dial, the wind's eye at its top; turned as one.
	local out = {'<div id="wg-dial">'}
	for k = 0, SEGS - 1 do
		local deg = k * SEG_DEG
		local t = worth(r, deg > 180 and 360 - deg or deg)
		local h = t and 5 + 6 * t or 4
		local x, y = on_ring(deg, G_R)
		out[#out + 1] = string.format('<div class="seg" id="ws%d" style="left: %.1fdp; top: %.1fdp; height: %.1fdp; transform: rotate(%ddeg);"></div>',
			k, x - 3, y - h / 2, h, deg)
	end
	out[#out + 1] = '<img id="wg-ptr" src="icon:map.wind"/></div>'
	-- The vessel: her own proportions, and a longer hull drawn longer.
	local len = math.max(40, math.min(68, 36 + 2.8 * r.length))
	local wide = math.max(16, len * r.beam / math.max(0.1, r.length))
	out[#out + 1] = image("wg-boat", r.icon, G_C, G_C, wide, len)
	out[#out + 1] = image("wg-sail", "vessel_sail", G_C, G_C - r.mast * len, wide * 1.7, wide * 1.7)
	out[#out + 1] = image("wg-bow", "bow", G_C, G_C - G_R + 13, 11, 9)
	out[#out + 1] = '<div id="wg-n">N</div>'
	g.inner_rml = table.concat(out)
	local o = {}
	for i, name in ipairs(LADDER) do
		o[#o + 1] = string.format('<div class="wl" id="wl%d" style="left: %ddp;">%s</div>', i, (i - 1) * 31, name)
	end
	l.inner_rml = table.concat(o)
	gauge_for = r.name
	shown = {}
end

-- THE FIRST GAUGE OF A SESSION took a tenth of a second to lay out and paint, on the frame
-- somebody took a tiller: a stop they saw, and everybody sailing with them. So it is shown
-- once behind the loading screen, for a vessel that is none.
local REHEARSE = 4               -- frames of it
local rehearsed = 0
local function no_vessel()
	local polar = {}
	for i = 1, 37 do polar[i] = i / 37 end
	return {name = "-", icon = "vessel_holkas", length = 10, beam = 3, mast = 0.1, from_deg = 30, north_deg = 10,
		dead_deg = 50, polar = polar, polar_best = 1, polar_worst = 0, polar_full = true, best_share = 0.5,
		sail_share = 1, brace_deg = 10, off_wind_deg = 90, wind_speed = 6, beaufort = "a fresh breeze", point = "beam reach", speed = 1, hull = 1, hull_max = 1, turning = "", tack = "", ladder = rehearsed % 4}
end

local function update_wind(stand_in)
	local panel = mini_doc and mini_doc:GetElementById("wind")
	if not panel then return end
	local r = stand_in or engine.raft()
	if not r then
		if wind_shown then panel.style.display = "none"; wind_shown = false end
		return
	end
	if not wind_shown then panel.style.display = "block"; wind_shown = true end
	if gauge_for ~= r.name then build_gauge(r) end
	-- The dial turns; its colours move only when the sail is set or stowed
	-- (the speed map keeps its shape in any wind).
	put_turn("wg-dial", r.from_deg)
	for k = 0, SEGS - 1 do
		local deg = k * SEG_DEG
		put("ws" .. k, "c", seg_rgba(worth(r, deg > 180 and 360 - deg or deg), r.polar_full),
			function(e, v) e.style["background-color"] = v end)
	end
	-- The yard: + is the starboard end forward, anticlockwise from above.
	put("wg-sail", "d", r.sail_share > 0 and "block" or "none", function(e, v) e.style.display = v end)
	put_turn("wg-sail", -r.brace_deg)
	local nx, ny = on_ring(r.north_deg, G_R + 13)
	put("wg-n", "x", string.format("%.1fdp", nx - 6), function(e, v) e.style.left = v end)
	put("wg-n", "y", string.format("%.1fdp", ny - 6), function(e, v) e.style.top = v end)
	-- The words.
	put_text("wind-name", esc(r.name))
	put_text("wind-speed", string.format("%.1f m/s", math.abs(r.speed) < 0.05 and 0 or r.speed))
	put("wind-hull", "w", string.format("%.0f%%", 100 * math.max(0, math.min(1, r.hull / math.max(1, r.hull_max)))),
		function(e, v) e.style.width = v end)
	local how = r.turning ~= "" and r.turning or (r.tack ~= "" and ("wind from " .. r.tack) or "")
	local colour, say
	if r.sail_share <= 0 then
		colour, say = "#ffffffa0", "sail stowed"
	elseif r.best_share <= 0 then
		-- The shorter way out of the no-go zone: away from the wind.
		colour, say = "#f08a7a", r.from_deg >= 0 and "too close to the wind: turn left" or "too close to the wind: turn right"
	else
		local t = worth(r, r.off_wind_deg) or 0
		colour = t > 0.66 and "#9fe39a" or "#f0d27a"
		say = string.format("this heading: %.0f%% of her best", 100 * r.best_share)
	end
	put_text("wind-txt", string.format('Wind %.1f m/s, %s<br/>%s%s<br/><span style="color: %s;">%s</span>',
		r.wind_speed, esc(r.beaufort), esc(r.point), how ~= "" and (", " .. esc(how)) or "", colour, say))
	-- The ladder: back, stop, row, reef, half, full -- this rung lit.
	for i = 1, #LADDER do
		put("wl" .. i, "on", i == r.ladder + 2, function(e, v) e:SetClass("wl-on", v) end)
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
	local name = mini_doc:GetElementById("mm-n")
	if name and name.inner_rml ~= m.biome then name.inner_rml = m.biome end
	update_mini_marks(shown_marks(), e)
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
	map.edit_save()        -- closed over an open box: the words are kept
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

-- THE MARKER EDITOR: a name and an icon (map.json's pin_kinds) for one of the
-- player's own marks, in a box beside it. The mark is on the map from the
-- click, and each choice shows on it at once; Cancel puts back what it was,
-- which for a new one is nothing. While the box is open the keyboard is the
-- text field's (ui.cpp, typing()).
local edit = nil           -- {id, fresh, label, kind, was_label, was_kind}

function map.editing() return edit ~= nil end

local function edit_field()
	local e = doc:GetElementById("edit-name")
	return Element.As.ElementFormControlInput(e)
end

local function edit_icons()
	local out, name = {}, ""
	local kinds = engine.map_pin_kinds()
	-- A discovered site's pin has an icon of its own: offered too, so a
	-- change can be undone.
	local own = true
	for _, k in ipairs(kinds) do if k.kind == edit.was_kind then own = false end end
	if own then table.insert(kinds, 1, {kind = edit.was_kind, name = "As found"}) end
	for _, k in ipairs(kinds) do
		local on = k.kind == edit.kind
		if on then name = k.name end
		out[#out + 1] = string.format('<div class="ik%s" onclick="map.edit_icon(\'%s\')"><img src="icon:map.%s"/></div>',
			on and " ik-on" or "", k.kind, k.kind)
	end
	doc:GetElementById("edit-icons").inner_rml = table.concat(out)
	set("edit-kind", esc(name))
end

local function edit_close()
	edit = nil
	edit_field():Blur()
	doc:GetElementById("edit").style.display = "none"
end

local function edit_open(m, fresh)
	edit = {id = m.id, fresh = fresh, label = m.label, kind = m.kind, was_label = m.label, was_kind = m.kind}
	follow = false         -- the map holds still under the box
	doc:GetElementById("edit").style.display = "block"
	edit_icons()
	local e = edit_field()
	e.value = m.label
	e:Focus()
	e:Select()
end

function map.edit_icon(kind)
	if not edit then return end
	edit.kind = kind
	engine.map_edit(edit.id, edit.label, edit.kind)
	edit_icons()
	edit_field():Focus()
end

function map.edit_typed(event)
	if not edit then return end
	edit.label = event.parameters["value"] or ""
	engine.map_edit(edit.id, edit.label, edit.kind)
	if event.parameters["linebreak"] then map.edit_save() end     -- Enter
end

function map.edit_save()
	if not edit then return end
	engine.map_edit(edit.id, (edit.label:gsub("^%s+", ""):gsub("%s+$", "")), edit.kind)
	edit_close()
end

function map.edit_cancel()
	if not edit then return end
	if edit.fresh then engine.map_unpin(edit.id)
	else engine.map_edit(edit.id, edit.was_label, edit.was_kind) end
	edit_close()
end

function map.edit_delete()
	if not edit then return end
	engine.map_unpin(edit.id)
	edit_close()
end

-- Beside its marker, on the screen, and on the side away from the player's
-- arrow, which is drawn over everything (map_renderer's draw_arrows).
local function place_editor(m)
	if not edit then return end
	local mark
	for _, k in ipairs(engine.map_marks()) do if k.id == edit.id then mark = k end end
	if not mark then edit_close() return end
	local box = doc:GetElementById("edit")
	local w, h = box.offset_width, box.offset_height
	local x, y = engine.map_to_screen(mark.x, mark.z)
	local ax = engine.map_to_screen(m.x, m.z)
	local gap = m.height * 0.022
	local left = x + gap
	if (ax > x + gap / 2 and x - gap - w > 0) or left + w > m.width then left = x - gap - w end
	left = math.max(4, math.min(m.width - w - 4, left))
	local top = math.max(m.height * 0.06, math.min(m.height - h - 4, y - h / 3))
	box.style.left = string.format("%dpx", math.floor(left + 0.5))
	box.style.top = string.format("%dpx", math.floor(top + 0.5))
end

-- Right click: a marker of the player's own where the cursor is, opened for
-- its name and icon, or -- on one of their own -- that one opened again. A
-- script's mark (a tablet's reveal) and the engine's (where they fell) are not
-- theirs to change.
function map.right_click(px, py)
	map.edit_save()
	for _, m in ipairs(engine.map_marks()) do
		if m.mine then
			local x, y = engine.map_to_screen(m.x, m.z)
			if (x - px) ^ 2 + (y - py) ^ 2 < 14 * 14 then
				edit_open(m, false)
				return "editing", m.id
			end
		end
	end
	local wx, wz = engine.map_to_world(px, py)
	local id = engine.map_pin(wx, wz)
	for _, m in ipairs(engine.map_marks()) do
		if m.id == id then edit_open(m, true) end
	end
	return "pinned", id
end

function map.down(event)
	local b = tonumber(event.parameters["button"]) or 0
	if b == 0 then
		map.edit_save()        -- a click off the box keeps what was typed
		dragging = true
	end
	if b == 2 and open and engine.map().ready then
		local x = tonumber(event.parameters["mouse_x"]) or mouse_x
		local y = tonumber(event.parameters["mouse_y"]) or mouse_y
		if x and y then ping.set(engine.map_to_world(x, y)) end
	end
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

local function rehearse()
	if rehearsed > REHEARSE or not mini_doc or mini_shown then return end
	rehearsed = rehearsed + 1
	if rehearsed <= REHEARSE then
		mini_doc:Show()
		mini_doc:PushToBack()        -- behind the loading screen
		update_wind(no_vessel())
	else
		update_wind()
		mini_doc:Hide()
	end
end

function map.update(show_mini)
	if loading.is_open() then rehearse() end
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
	update_full_marks(shown_marks())
	update_seen()
	place_editor(m)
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
