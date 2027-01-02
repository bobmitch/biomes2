-- The in-game HUD (game/ui/hud.rml): the crosshair and what E would do, the
-- hotbar, health with the foods eaten over it, stamina, the clock, the
-- message line, and the dig radius (the "dig_radius" tunable, , and . step).
--
-- Every frame it asks the engine for the player (engine.player()) and the
-- inventory, and touches an element only when what it shows has changed:
-- RmlUi lays a document out again whenever its content changes.

local keys = require("widgets").keys
local prose = require("widgets").prose

hud = {}

local doc
local names = {}        -- the dig radius choices, by tunable value + 1
local last = {}         -- what each element last showed, by element id
local hidden = false
local hotbar_hidden = false
local msgs = {}         -- {text, born}
local kMsgLife = 5.0
local kMsgMax = 5
-- Toasts: the journal entries that announced themselves (ADR-009 decision
-- 4). A toast is a flag on an entry, not a system of its own -- the engine
-- hands them over once and they stay in the log for the journal screen.
local toasts = {}       -- {text, subject, born}
local kToastLife = 7.0
local kToastMax = 3
local kToastChars = 130

-- A toast is a glance: the first wood teaches forty pieces, and naming them
-- all filled the screen's side. The journal keeps the whole of it.
local function brief(s)
	if #s <= kToastChars then return s end
	local cut = s:sub(1, kToastChars):match("^(.*), ") or s:sub(1, kToastChars):match("^(.*) ")
	if not cut then return s end
	return cut .. "... and more, in the journal"
end

local function esc(s)
	return (tostring(s):gsub("&", "&amp;"):gsub("<", "&lt;"):gsub(">", "&gt;"))
end

-- Sets an element's content when it differs from what it showed.
local function set(id, rml)
	if last[id] == rml then return end
	last[id] = rml
	local el = doc:GetElementById(id)
	if el then el.inner_rml = rml end
end

local function set_width(id, frac)
	local v = string.format("%.1f%%", math.max(0, math.min(1, frac)) * 100)
	local key = id .. ".w"
	if last[key] == v then return end
	last[key] = v
	doc:GetElementById(id).style.width = v
end

local function set_opacity(id, a)
	local v = string.format("%.2f", a)
	local key = id .. ".o"
	if last[key] == v then return end
	last[key] = v
	doc:GetElementById(id).style.opacity = v
end

local function set_class(id, cls, on)
	local key = id .. "." .. cls
	if last[key] == on then return end
	last[key] = on
	doc:GetElementById(id):SetClass(cls, on)
end

-- "12:34", "9:05", "45 s"
function hud.duration(s)
	s = math.max(0, math.floor(s + 0.5))
	if s < 60 then return s .. " s" end
	return string.format("%d:%02d", math.floor(s / 60), s % 60)
end

function hud.init(ctx)
	doc = ctx:LoadDocument("game/ui/hud.rml")
	if not doc then
		engine.log("hud: could not load game/ui/hud.rml")
		return false
	end
	for _, t in ipairs(engine.tunables()) do
		if t.id == "dig_radius" and t.choices then names = t.choices end
	end
	doc:Show()
	return true
end

-- The message line: anything the engine said since the last frame, the
-- newest at the bottom, each fading out over its last second.
local function update_messages()
	local now = engine.time()
	local changed = false
	for _, m in ipairs(engine.messages()) do
		msgs[#msgs + 1] = {text = m, born = now}
		changed = true
	end
	while #msgs > kMsgMax do table.remove(msgs, 1); changed = true end
	while #msgs > 0 and now - msgs[1].born > kMsgLife do table.remove(msgs, 1); changed = true end
	if changed then
		local rows = {}
		for i, m in ipairs(msgs) do
			rows[#rows + 1] = string.format('<div id="msg%d"><span class="line">%s</span></div>', i, keys(prose(m.text)))
		end
		last["msgs"] = nil
		set("msgs", table.concat(rows))
		for i = 1, kMsgMax do last["msg" .. i .. ".o"] = nil end
	end
	for i, m in ipairs(msgs) do
		set_opacity("msg" .. i, math.min(1, kMsgLife - (now - m.born)))
	end
end

-- Toasts stack under the clock, newest at the bottom, each fading over its
-- last second. Drained from the engine, so one is raised exactly once.
local function update_toasts()
	local now = engine.time()
	local changed = false
	for _, t in ipairs(engine.toasts()) do
		toasts[#toasts + 1] = {text = t.text, subject = t.subject, born = now}
		changed = true
	end
	while #toasts > kToastMax do table.remove(toasts, 1); changed = true end
	while #toasts > 0 and now - toasts[1].born > kToastLife do table.remove(toasts, 1); changed = true end
	if changed then
		local rows = {}
		for i, t in ipairs(toasts) do
			local icon = ""
			-- An item's icon only: a skill's subject (a skill id) has none,
			-- and RmlUi draws an image it cannot load as a white box.
			if t.subject and t.subject ~= "" and engine.item(t.subject) then
				icon = string.format('<img src="icon:%s"/>', t.subject)
			end
			rows[#rows + 1] = string.format('<div class="toast" id="toast%d">%s<span>%s</span></div>',
				i, icon, prose(brief(t.text)))
		end
		last["toasts"] = nil
		set("toasts", table.concat(rows))
		for i = 1, kToastMax do last["toast" .. i .. ".o"] = nil end
	end
	for i, t in ipairs(toasts) do
		set_opacity("toast" .. i, math.min(1, kToastLife - (now - t.born)))
	end
end

-- A worn thing's bar along the foot of its slot, green to red, nothing on one
-- as made; broken, the whole slot is marked. The hotbar's, the bag's and the
-- worn slots' (docs/adr-034).
function hud.condition_rml(c, width)
	if c >= 0.9995 then return "" end
	if c <= 0 then return '<div class="broke"></div>' end
	local r = math.floor(math.min(1, 2 * (1 - c)) * 200 + 40)
	local g = math.floor(math.min(1, 2 * c) * 170 + 40)
	return string.format('<div class="cond"><div style="width: %ddp; background-color: rgb(%d, %d, 50);"></div></div>',
		math.max(2, math.floor(width * c + 0.5)), r, g)
end

local function update_hotbar(p)
	local inv = engine.inventory()
	local rows = {}
	for i = 1, 8 do
		local s = inv[i]
		local cls = (p.equipped == i) and "slot equipped" or "slot"
		local inner = string.format('<div class="key">%d</div>', i)
		if s and s.id ~= "" then
			inner = inner .. string.format('<img src="icon:%s"/>', s.id)
			if s.count > 1 then inner = inner .. string.format('<div class="count">%d</div>', s.count) end
			inner = inner .. hud.condition_rml(s.condition, 42)
		end
		rows[#rows + 1] = string.format('<div class="%s">%s</div>', cls, inner)
	end
	set("hotbar", table.concat(rows))
end

local function update_vitals(p)
	-- Foods: icon, time left, and a bar for its share of its time; the
	-- border lights when it can be eaten again.
	local rows = {}
	for i, f in ipairs(p.foods) do
		rows[#rows + 1] = string.format(
			'<div class="food%s"><img src="icon:%s"/><div class="time">%s</div>' ..
			'<div class="left" style="width: %ddp;"></div></div>',
			f.can_eat and " hungry" or "", f.id, hud.duration(f.time_left), math.floor(40 * f.share + 0.5))
	end
	set("foods", table.concat(rows))

	-- Bleeding and burning (docs/adr-034): faint with a bar filling while one is
	-- building, then lit with the bar as the time it has left. A remedy at work is
	-- one too, by its item's icon.
	rows = {}
	for _, c in ipairs(p.conditions or {}) do
		local on = c.left > 0
		rows[#rows + 1] = string.format(
			'<div class="cnd%s"><img src="icon:%s"/><div class="time" style="width: %ddp;"></div></div>',
			on and " on " .. c.id or "", c.icon ~= "" and c.icon or "ui." .. c.id, math.floor(30 * (on and c.left or c.meter) + 0.5))
	end
	set("conds", table.concat(rows))

	-- A blow just landed: the screen reddens and fades (engine side: g_hurt).
	set_opacity("hurt", 0.35 * (p.hurt or 0))

	set_width("health-fill", p.max_health > 0 and p.health / p.max_health or 0)
	set("health-text", string.format("%d / %d", math.floor(p.health + 0.5), math.floor(p.max_health + 0.5)))

	-- Poise shows only while some is gone (docs/adr-033): what one more blow meets.
	set_width("poise-fill", p.poise or 1)
	set_opacity("poise", ((p.poise or 1) < 0.999 or p.staggered) and 1 or 0)
	set_class("poise", "broken", p.staggered == true)

	-- Stamina shows while it is in use or coming back, then fades away.
	local full = p.stamina >= p.max_stamina - 0.5
	local a = 1
	if full then a = math.max(0, 1 - (p.since_stamina - 2.0)) end
	set_opacity("stamina-box", p.walking and a or 0)
	set_width("stamina-fill", p.max_stamina > 0 and p.stamina / p.max_stamina or 0)
	set("stamina-text", string.format("%d / %d", math.floor(p.stamina + 0.5), math.floor(p.max_stamina + 0.5)))
	set_class("stamina", "empty", p.stamina <= 0.5)

	-- Breath shows while the head is under water or it is still coming back.
	local mb = p.max_breath or 0
	local br = p.breath or mb
	set_opacity("breath-box", (p.walking and mb > 0 and br < mb - 0.05) and 1 or 0)
	set_width("breath-fill", mb > 0 and br / mb or 0)
	set("breath-text", string.format("Breath %d s", math.floor(br + 0.5)))
	set_class("breath", "empty", br <= 0.05)

	local h = math.floor(p.hour)
	local m = math.floor((p.hour - h) * 60)
	set("clock", string.format("Day %d &nbsp;·&nbsp; %02d:%02d", p.day, h, m))
end

-- Stealth (docs/adr-007-*): how loud the player is (the source level, 30 to
-- 85 dB across the bar) and how visible (posture and speed x the light on
-- them). Shown while walking, brighter crouched.
local function update_stealth(p)
	set_opacity("stealth", p.walking and (p.crouching and 1 or 0.55) or 0)
	set_class("stealth", "crouched", p.crouching)
	local loud = p.noise_db > -50 and string.format("%d dB", math.floor(p.noise_db + 0.5)) or "silent"
	set("stealth-state", string.format("%s &nbsp; %s &nbsp; seen %d%%", p.crouching and "crouched" or "standing",
		loud, math.floor(100 * p.visibility * p.light + 0.5)))
	set_width("noise-fill", (p.noise_db - 30) / 55)
	set_width("seen-fill", p.visibility * p.light)
end

-- Creature nameplates (ADR-017 decision 3): a name, its quality stars and a
-- health bar over the head. Shown for a creature within kPlateNear metres,
-- or within the engine's 40 m for kPlateHurt seconds after it was struck,
-- or while it is hurt and within kPlateHurtNear -- the engine only lists
-- what is in clear view. Positions are fractions of the view, rounded to a
-- tenth of a per cent so a still camera does not lay the document out again.
local kPlateNear = 12
local kPlateHurt = 8
local kPlateHurtNear = 25
local kPlateMax = 6

local function update_plates()
	local list = engine.creatures()
	local out = {}
	local n = 0
	for _, c in ipairs(list) do
		local recent = c.hurt_s >= 0 and c.hurt_s < kPlateHurt
		local wounded = c.health < c.max_health - 0.01 and c.dist < kPlateHurtNear
		if c.dist < kPlateNear or recent or wounded then
			n = n + 1
			if n > kPlateMax then break end
			local stars = ""
			for _ = 1, c.stars do stars = stars .. '<img src="icon:ui.star"/>' end
			local frac = math.max(0, math.min(1, c.health / math.max(c.max_health, 0.001)))
			-- A person (ADR-022's npc) shows a name and nothing else.
			local bar = c.npc and "" or string.format(
				'<div class="pbar"><div class="pfill" style="width: %.0f%%;"></div></div>', frac * 100)
			out[#out + 1] = string.format(
				'<div class="plate" style="left: %.1f%%; top: %.1f%%;">' ..
				'<div class="pname">%s</div>%s%s%s</div>',
				c.sx * 100, c.sy * 100, esc(c.name),
				(c.bleeding or c.burning) and ('<div class="pstars">' .. (c.bleeding and '<img src="icon:ui.bleed"/>' or '') ..
					(c.burning and '<img src="icon:ui.burn"/>' or '') .. '</div>') or "",
				stars ~= "" and ('<div class="pstars">' .. stars .. '</div>') or "",
				bar)
		end
	end
	-- Other people: their names, nearest first, at whatever distance they are listed.
	for _, p in ipairs(engine.people()) do
		out[#out + 1] = string.format('<div class="plate" style="left: %.1f%%; top: %.1f%%;"><div class="pname person">%s</div></div>',
			p.sx * 100, p.sy * 100, esc(p.name))
	end
	set("plates", table.concat(out))
end

-- The inventory shows its own top row; the HUD's hotbar goes while it is open.
function hud.set_hotbar_hidden(h)
	hotbar_hidden = h
end

local last_draw
function hud.update(paused)
	if not doc then return end
	if paused ~= hidden then
		hidden = paused
		if paused then doc:Hide() else doc:Show() end
	end
	if paused then return end

	local prompt = engine.prompt()
	set("prompt", prompt ~= "" and ('<span class="line">' .. keys(esc(prompt)) .. "</span>") or "")
	update_messages()
	update_toasts()
	-- The sailing gauge stands where they do (minimap.rml).
	set_class("toasts", "aside", engine.raft() ~= nil)
	-- Under an open panel they stood half hidden: up, where the minimap was.
	set_class("toasts", "up", inventory.is_open() or journal.is_open() or build.is_open())

	local p = engine.player()
	if not p then return end
	-- Digging is a TOOL, not a mouse button (ADR-009 decision 13), so the
	-- radius line is only there when the jackhammer is in hand.
	if p.hand == "dig" then
		local i = math.floor(engine.get("dig_radius") + 0.5)
		set("dig", keys("<span>radius " .. esc(names[i + 1] or "?") ..
			" &nbsp;&nbsp; [click] dig &nbsp; [right click] fill &nbsp; [, .] size</span>"))
	else
		set("dig", "")
	end
	-- The bow's draw: wide at rest, closed on the crosshair when it is all the way back.
	set_class("draw", "on", p.draw >= 0)
	if p.draw >= 0 then
		local off = math.floor(6 + 26 * (1 - p.draw) + 0.5)
		if off ~= last_draw then
			last_draw = off
			doc:GetElementById("dl").style.left = string.format("%ddp", -off - 2)
			doc:GetElementById("dr").style.left = string.format("%ddp", off)
		end
		set_class("draw", "full", p.draw >= 1)
	end
	if hotbar_hidden then set("hotbar", "") else update_hotbar(p) end
	update_vitals(p)
	update_stealth(p)
	update_plates()
end
