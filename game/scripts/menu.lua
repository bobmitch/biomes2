-- The pause menu: main, options, controls (game/ui/menu.rml).
--
-- Global, because the document's inline handlers (onclick="menu.resume()")
-- run in the global environment.

local widgets = require("widgets")
local settings = require("settings")

menu = {}

local doc
local screen = "main"
local open = false
local graphics          -- the binder over the "Graphics" tunables
local audio             -- ... and over the "Audio" ones
local back_to           -- set: the options screen was opened from elsewhere (the main menu)

-- What the controls screen lists. Kept here rather than read from C++: it is
-- presentation, and the day keys become rebindable this table becomes the
-- binding table.
local KEYS = {
	{"Esc", "Pause menu; back; resume"},
	{"F1  or  `", "Tuning panel"},
	{"Mouse", "Look (click to capture); walking, orbit the camera"},
	{"Wheel", "Walking: camera distance, in to first person; flying: speed"},
	{"W A S D", "Move"},
	{"Q / E", "Down / up (flying)"},
	{"Shift", "Sprint (uses stamina); fly faster"},
	{"Caps Lock", "Walk (toggle)"},
	{"Tab", "Inventory (8 x 4; the top row is the hotbar)"},
	{"1 - 8", "Use the hotbar: eat a food, equip or put away a tool; in the bag, move what is under the mouse there"},
	{"E", "Pick up or use what the crosshair is on; close a station's panel"},
	{"J", "Journal and skills"},
	{"M", "Map"},
	{"F10", "Walk (third person) / fly"},
	{"Space", "Jump (uses stamina); swim up"},
	{"Ctrl", "Crouch (toggle); at a jog or a sprint, dodge that way (uses stamina); in water, dive"},
	{"Click", "Use what is in hand: swing, place a piece, throw a spear"},
	{"Right click", "Hold to aim a throw; with the hammer, the build menu; in the bag, use or equip"},
	{"Middle click", "With the hammer, take a piece back; thrust a spear; on the map, ping"},
	{"Q", "With the hammer, snapping on / off (hold Alt: free)"},
	{", / .", "Jackhammer: dig radius smaller / larger (0.5 m, one voxel, to 8 m)"},
	{"F", "Carry a torch (debug; equip the torch from the hotbar)"},
	{"V / C", "Drop a campfire / clear them"},
	{"PgUp / PgDn", "Time of day +/- 30 min (Shift: 5 min)"},
	{"H", "Run the clock fast (a day is 30 minutes otherwise)"},
	{"[  ]", "Calmer / stormier"},
	{"\\", "Automatic weather"},
	{";", "Turn the wind 45 degrees"},
	{"- / =", "Tree draw distance"},
	{"Shift + , / .", "Exposure -/+ half a stop"},
	{"U", "Tonemap: AgX / ACES / raw"},
	{"F6 / F9", "Save / load edits, felled trees, picked plants and the player"},
	{"F11", "Debug: Zeus' bolt where you look -- a 90 m crater and a blast"},
	{"F2", "Frame profile: by system, every pass, off"},
	{"F5", "Reload shaders"},
	{"L G Y O N B Z P", "A/B: shadows, grass, TAA, AO, mist, canopy, GI, parallax"},
	{"Shift + M / T / K", "Wireframe / texture / water debug"},
	{"F3 / F4 / F7", "Clouds (Shift: rain) / ripples / reflections"},
}

local function build_controls()
	local rows = {}
	for _, k in ipairs(KEYS) do
		rows[#rows + 1] = string.format('<tr><td class="key">%s</td><td class="what">%s</td></tr>',
			widgets.escape(k[1]), widgets.escape(k[2]))
	end
	doc:GetElementById("keys").inner_rml = table.concat(rows)
end

-- The display rows are rebuilt each time the screen opens: the monitor's
-- modes and the window's size can both have changed.
local function build_display()
	local d = engine.display()
	local modes = engine.display_modes()
	local have = false
	for _, m in ipairs(modes) do
		if m.width == d.width and m.height == d.height then have = true end
	end
	if not have then table.insert(modes, 1, {width = d.width, height = d.height}) end

	local res = {}
	for _, m in ipairs(modes) do
		local v = m.width .. "x" .. m.height
		res[#res + 1] = string.format('<option value="%s"%s>%d x %d</option>', v,
			(m.width == d.width and m.height == d.height) and ' selected=""' or "", m.width, m.height)
	end
	local function opt(v, label, cur)
		return string.format('<option value="%s"%s>%s</option>', v, v == cur and ' selected=""' or "", label)
	end
	doc:GetElementById("opt-display").inner_rml =
		'<div class="row"><div class="label">Display mode</div><select id="opt-mode">' ..
		opt("windowed", "Windowed", d.mode) .. opt("borderless", "Borderless fullscreen", d.mode) ..
		'</select></div>' ..
		'<div class="row"><div class="label">Resolution</div><select id="opt-res">' .. table.concat(res) ..
		'</select></div>' ..
		'<div class="row toggle"><input type="checkbox" id="opt-vsync"' .. (d.vsync and ' checked=""' or "") ..
		'/><span class="label">V-sync</span></div>'
	doc:GetElementById("opt-display-now").inner_rml =
		string.format("now %d x %d, %s", d.width, d.height, d.mode)
end

function menu.apply_display()
	local mode = doc:GetElementById("opt-mode"):GetAttribute("value")
	local res = doc:GetElementById("opt-res"):GetAttribute("value") or ""
	local w, h = res:match("^(%d+)x(%d+)$")
	local d = engine.display()
	engine.apply_display{
		width = tonumber(w) or d.width,
		height = tonumber(h) or d.height,
		mode = mode or d.mode,
		vsync = doc:GetElementById("opt-vsync"):HasAttribute("checked"),
	}
	settings.save(settings.capture(widgets))
	build_display()
end

-- Who is in the world, and for its host what a friend types to come into it.
-- Rebuilt only when it says something else: the button in it is being clicked.
local company_was
local function build_company()
	local c = engine.company()
	local others = #c.people > 1
	local out = {}
	if others or c.guest then
		out[#out + 1] = "<h2>" .. (c.guest and widgets.escape("With " .. c.host) or "In this world") .. "</h2>"
		for _, p in ipairs(c.people) do
			local side = p.you and "you" or p.host and "host" or ""
			if p.ping >= 0 then side = side .. (side ~= "" and " · " or "") .. string.format("%d ms", math.floor(p.ping / 10 + 0.5) * 10) end
			out[#out + 1] = string.format('<div class="one">%s <span class="side">%s</span></div>', widgets.escape(p.name), side)
		end
	end
	if not c.guest then
		if c.open then
			out[#out + 1] = "<h2>Friends can join at</h2>"
			for i = 1, math.min(3, #c.addresses) do
				out[#out + 1] = '<div class="address">' .. widgets.escape(c.addresses[i]) .. "</div>"
			end
			out[#out + 1] = '<button id="btn-friends" class="small" onclick="menu.let_friends(false)">Stop letting friends join</button>'
		elseif c.wanted then
			out[#out + 1] = '<div class="side">Opening the world to friends</div>'
		else
			out[#out + 1] = '<button id="btn-friends" class="small" onclick="menu.let_friends(true)">Let friends join</button>'
		end
		if c.why ~= "" then out[#out + 1] = '<div class="why">' .. widgets.escape("Friends cannot join: " .. c.why) .. "</div>" end
	end
	local all = table.concat(out)
	if all == company_was then return end
	company_was = all
	doc:GetElementById("company").inner_rml = all
	-- It stands still only for somebody on their own.
	doc:GetElementById("title").inner_rml = (others or c.guest) and "Menu" or "Paused"
	doc:GetElementById("btn-to-menu").inner_rml = c.guest and "Leave to main menu" or "Save and quit to main menu"
	doc:GetElementById("btn-quit").inner_rml = c.guest and "Leave and quit" or "Save and quit"
end

-- Done on the next frame, not inside the click on what it replaces.
local friends_asked
function menu.let_friends(on) friends_asked = on end

function menu.init(ctx)
	doc = ctx:LoadDocument("game/ui/menu.rml")
	if not doc then
		engine.log("menu: could not load game/ui/menu.rml")
		return false
	end
	build_controls()
	graphics = widgets.build(doc, doc:GetElementById("opt-graphics"), widgets.group("Graphics"))
	audio = widgets.build(doc, doc:GetElementById("opt-audio"), widgets.group("Audio"))
	return true
end

function menu.is_open() return open end

function menu.show_screen(name)
	if screen == "options" and name ~= "options" then settings.save(settings.capture(widgets)) end
	-- Opened from the main menu: going "back" hands it back, closed.
	if name == "main" and back_to then
		local f = back_to
		back_to = nil
		screen = "main"
		open = false
		doc:Hide()
		f()
		return
	end
	for _, s in ipairs{"main", "options", "controls"} do
		doc:GetElementById("screen-" .. s):SetClass("hidden", s ~= name)
	end
	doc:GetElementById("panel"):SetClass("wide", name ~= "main")
	if name == "options" then
		build_display()
		graphics:refresh()
		audio:refresh()
	end
	screen = name
end

function menu.open()
	if open then return end
	open = true
	engine.sound("ui_open")
	engine.set_paused(true)
	engine.capture_mouse(false)
	menu.show_screen("main")
	build_company()
	doc:Show()
	-- The panel stays usable over the menu: time and weather can be
	-- auditioned on a frozen frame.
	if tuning then tuning.raise() end
end

-- The options screen for someone else (the main menu): Back calls `on_back`.
function menu.open_options(on_back)
	back_to = on_back
	open = true
	menu.show_screen("options")
	doc:Show()
end

-- Save and quit, to the main menu or out. A failed save stays here and says so.
function menu.save_quit(to_menu)
	local err = engine.save_and_quit(to_menu)
	doc:GetElementById("quit-msg").inner_rml = widgets.escape(err)
end

function menu.resume()
	if not open then return end
	if screen ~= "main" then menu.show_screen("main") end
	open = false
	engine.sound("ui_close")
	doc:Hide()
	engine.set_paused(false)
	engine.capture_mouse(true)
end

-- Esc inside the menu: back out one screen, then resume.
function menu.back()
	if screen ~= "main" then menu.show_screen("main") else menu.resume() end
end

function menu.toggle_tuning()
	if tuning then tuning.toggle() end
end

function menu.update()
	if friends_asked ~= nil then
		engine.let_friends(friends_asked)
		friends_asked = nil
	end
	if open and screen == "main" and not back_to then build_company() end
	if open and screen == "options" and graphics then graphics:refresh() end
	if open and screen == "options" and audio then audio:refresh() end
end

return menu
