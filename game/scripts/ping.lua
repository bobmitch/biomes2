-- THE PING: a place pointed out on the full map (middle click), shown for
-- map.json's ping_s in the play view (game/ui/ping.rml) and, through
-- ping.at(), on both maps. One at a time and never saved: a marker is what
-- lasts. Its time runs only while the play view shows, so reading the map
-- after pinging spends none of it.

ping = {}

local doc
local at = nil          -- {x, z}
local left = 0          -- seconds
local shown = false
local FADE_S = 2
local EDGE = 0.44       -- the arrow's ellipse, as a share of the view
local last = {}         -- what each property last had: touched only on a change

local function put(id, key, value, apply)
	if last[id .. key] == value then return end
	last[id .. key] = value
	apply(doc:GetElementById(id), value)
end

function ping.init(ctx)
	doc = ctx:LoadDocument("game/ui/ping.rml")
	if not doc then engine.log("ping: could not load game/ui/ping.rml") end
end

function ping.set(x, z)
	at = {x = x, z = z}
	left = engine.map().ping_s
	engine.sound("ui_click")
end

function ping.clear() at = nil end

-- The place, or nil.
function ping.at() return at end

function ping.update(dt, visible)
	if not doc then return end
	if at and visible then
		left = left - dt
		if left <= 0 then at = nil end
	end
	local show = at ~= nil and visible
	if show ~= shown then
		shown = show
		if show then doc:Show() else doc:Hide() end
	end
	if not show then return end
	local sx, sy, on, dist = engine.view_point(at.x, at.z)
	local turn = 0
	if not on then
		-- On the ellipse, along the line from the middle to the place.
		local m = engine.map()
		local dx, dy = (sx - 0.5) * m.width, (sy - 0.5) * m.height
		turn = math.deg(math.atan(dy, dx))
		local k = EDGE / math.max(1e-6, math.sqrt((sx - 0.5) ^ 2 + (sy - 0.5) ^ 2))
		sx, sy = 0.5 + (sx - 0.5) * k, 0.5 + (sy - 0.5) * k
	end
	local w, h = doc.client_width, doc.client_height
	local dp = h / 1080 < 0.75 and 0.75 or h / 1080     -- ui.cpp's own scale
	local px, py = sx * w, sy * h
	local function left_of(e, v) e.style.left = v end
	local function top_of(e, v) e.style.top = v end
	put("at", "x", string.format("%dpx", math.floor(px - 17 * dp + 0.5)), left_of)
	put("at", "y", string.format("%dpx", math.floor(py - 17 * dp + 0.5)), top_of)
	put("dist", "x", string.format("%dpx", math.floor(px - 50 * dp + 0.5)), left_of)
	put("dist", "y", string.format("%dpx", math.floor(py + 21 * dp + 0.5)), top_of)
	put("icon", "src", on and "icon:map.ping" or "icon:map.ping_pip", function(e, v) e:SetAttribute("src", v) end)
	put("icon", "turn", on and "none" or string.format("rotate(%ddeg)", math.floor(turn + 0.5)),
		function(e, v) e.style.transform = v end)
	put("dist", "t", dist >= 1000 and string.format("%.1f km", dist / 1000) or string.format("%d m", math.floor(dist + 0.5)),
		function(e, v) e.inner_rml = v end)
	local a = string.format("%.2f", math.min(1, left / FADE_S))
	put("at", "a", a, function(e, v) e.style.opacity = v end)
	put("dist", "a", a, function(e, v) e.style.opacity = v end)
end
