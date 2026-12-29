-- THE PING: a place pointed out on the full map (middle click), shown for
-- map.json's ping_s in the play view (game/ui/ping.rml) and, through
-- ping.all(), on both maps, to every player there is. One of each player's at
-- a time and never saved: a marker is what lasts. Its time runs only while the
-- play view shows, so reading the map after pinging spends none of it.

ping = {}

local doc
local pings = {}        -- by player, 0 this one: {player, name, x, z, left}
local SETS = {"", "2", "3", "4"}      -- the ends of their ids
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

local function add(player, name, x, z)
	pings[player] = {player = player, name = name, x = x, z = z, left = engine.map().ping_s}
	engine.sound("ui_click")
end

function ping.set(x, z)
	add(0, "", x, z)
	engine.ping(x, z)
end

function ping.clear() pings = {} end

-- This player's own place, or nil.
function ping.at() return pings[0] end

-- Everybody's.
function ping.all()
	local out = {}
	for _, p in pairs(pings) do out[#out + 1] = p end
	table.sort(out, function(a, b) return a.player < b.player end)
	return out
end

local function left_of(e, v) e.style.left = v end
local function top_of(e, v) e.style.top = v end
local function opacity(e, v) e.style.opacity = v end
local function display(e, v) e.style.display = v end
local function text(e, v) e.inner_rml = v end

local function place(p, k)
	local sx, sy, on, dist = engine.view_point(p.x, p.z)
	local turn = 0
	if not on then
		-- On the ellipse, along the line from the middle to the place.
		local m = engine.map()
		local dx, dy = (sx - 0.5) * m.width, (sy - 0.5) * m.height
		turn = math.deg(math.atan(dy, dx))
		local s = EDGE / math.max(1e-6, math.sqrt((sx - 0.5) ^ 2 + (sy - 0.5) ^ 2))
		sx, sy = 0.5 + (sx - 0.5) * s, 0.5 + (sy - 0.5) * s
	end
	local w, h = doc.client_width, doc.client_height
	local dp = h / 1080 < 0.75 and 0.75 or h / 1080     -- ui.cpp's own scale
	local px, py = sx * w, sy * h
	put("at" .. k, "x", string.format("%dpx", math.floor(px - 17 * dp + 0.5)), left_of)
	put("at" .. k, "y", string.format("%dpx", math.floor(py - 17 * dp + 0.5)), top_of)
	put("dist" .. k, "x", string.format("%dpx", math.floor(px - 50 * dp + 0.5)), left_of)
	put("dist" .. k, "y", string.format("%dpx", math.floor(py + 21 * dp + 0.5)), top_of)
	put("icon" .. k, "src", on and "icon:map.ping" or "icon:map.ping_pip", function(e, v) e:SetAttribute("src", v) end)
	put("icon" .. k, "turn", on and "none" or string.format("rotate(%ddeg)", math.floor(turn + 0.5)),
		function(e, v) e.style.transform = v end)
	local far = dist >= 1000 and string.format("%.1f km", dist / 1000) or string.format("%d m", math.floor(dist + 0.5))
	if p.name ~= "" then far = require("widgets").escape(p.name) .. "<br/>" .. far end
	put("dist" .. k, "t", far, text)
	local a = string.format("%.2f", math.min(1, p.left / FADE_S))
	put("at" .. k, "a", a, opacity)
	put("dist" .. k, "a", a, opacity)
end

function ping.update(dt, visible)
	if not doc then return end
	for _, p in ipairs(engine.pings()) do add(p.player, p.name, p.x, p.z) end
	if visible then
		for k, p in pairs(pings) do
			p.left = p.left - dt
			if p.left <= 0 then pings[k] = nil end
		end
	end
	local all = ping.all()
	local show = #all > 0 and visible
	if show ~= shown then
		shown = show
		if show then doc:Show() else doc:Hide() end
	end
	if not show then return end
	for i, k in ipairs(SETS) do
		local on = all[i] and "block" or "none"
		put("at" .. k, "d", on, display)
		put("dist" .. k, "d", on, display)
		if all[i] then place(all[i], k) end
	end
end
