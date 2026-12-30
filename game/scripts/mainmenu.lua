-- The main menu (game/ui/mainmenu.rml): what a window opens on. Pick a
-- character and a world -- either may be new -- and play. Any character goes
-- into any world (ADR-015 decision 10). A world made by another world
-- generator version is listed but cannot be played; Regenerate keeps it
-- under a versioned name and makes a fresh world from the same seed.
--
-- Joining somebody else's world, the host is called from here (engine.join), so
-- that what he says to it is read here; once welcome, the engine starts again
-- in it.
--
-- The engine decides whether entering happens in place (the world behind the
-- menu is that seed) or by starting the engine again; engine.play says which.
--
-- Global, because the document's inline handlers run in the global
-- environment.

local widgets = require("widgets")
local esc = widgets.escape

mainmenu = {}

local doc
local open = false
local screen = "main"
local saves = {worlds = {}, characters = {}}
local sel_char, sel_world      -- names; a pending new one is in new_char / new_world
local new_char                 -- a name not yet on disk
local new_world                -- {name =, seed =}
local said_why = false         -- the engine's message has been shown
local calling = false          -- a host is being called
local confirm                  -- "world:<name>" / "character:<name>": the second click deletes
-- Rebuilt on the next update, never inside the click that asked for it: a
-- handler that replaces the list holding the element being clicked tears it
-- out from under the event being dispatched.
local dirty = false
-- What a click on Play asked for, until the loading screen is on the monitor.
-- Entering a world blocks for as long as its files take, so it waits a few
-- frames: asked for inside the click, the menu stood there frozen instead.
local pending
local kLoadingFrames = 4   -- the swap chain's three buffers, and one

local function find_world(name)
	for _, w in ipairs(saves.worlds) do
		if w.name == name then return w end
	end
end

local function have_char(name)
	for _, c in ipairs(saves.characters) do
		if c.name == name then return true end
	end
	return false
end

local function say(text)
	local id = screen == "play" and "message" or screen == "join" and "message-join" or "message-main"
	doc:GetElementById(id).inner_rml = esc(text or "")
end

-- A name as the engine will store it: letters, digits, '_' and '-'.
local function clean(s)
	s = (s or ""):gsub("^%s+", ""):gsub("%s+$", ""):gsub("[^%w_%-]", "_")
	return s:sub(1, 32)
end

local function refresh()
	saves = engine.saves()
	if sel_char and not have_char(sel_char) and sel_char ~= new_char then sel_char = nil end
	if sel_world and not find_world(sel_world) and not (new_world and sel_world == new_world.name) then
		sel_world = nil
	end
	if not sel_char then
		if have_char(saves.last_character) then sel_char = saves.last_character
		elseif saves.characters[1] then sel_char = saves.characters[1].name end
	end
	if not sel_world then
		local w = find_world(saves.last_world)
		if w and w.playable then sel_world = w.name
		else
			for _, x in ipairs(saves.worlds) do
				if x.playable then sel_world = x.name break end
			end
		end
	end
end

local function hour_text(h)
	local hh = math.floor(h)
	return string.format("%02d:%02d", hh, math.floor((h - hh) * 60))
end

local function build_main()
	local w = find_world(saves.last_world)
	local can = w and w.playable and have_char(saves.last_character)
	doc:GetElementById("btn-continue"):SetClass("hidden", not can)
	if can then
		doc:GetElementById("continue-what").inner_rml =
			esc(string.format("%s in %s · day %d, %s%s", saves.last_character, saves.last_world, w.day, hour_text(w.hour),
				saves.friends and " · friends can join" or ""))
	end
	doc:GetElementById("subtitle").inner_rml = esc(string.format("world generator v%d", saves.generator))
	say(saves.message)
end

local function del_button(kind, name)
	local key = kind .. ":" .. name
	local label = confirm == key and "Really delete?" or "Delete"
	return string.format('<button class="small danger" onclick="mainmenu.delete(\'%s\', \'%s\')">%s</button>',
		kind, name, label)
end

-- Both the play and the join screen's.
local function build_characters(id)
	local rows = {}
	if new_char then
		rows[#rows + 1] = string.format(
			'<div class="pick%s"><div class="hit" onclick="mainmenu.pick_char(\'%s\')"><span class="name">%s</span>' ..
			'<span class="meta">new · made when you play</span></div></div>',
			sel_char == new_char and " selected" or "", new_char, esc(new_char))
	end
	for _, c in ipairs(saves.characters) do
		rows[#rows + 1] = string.format(
			'<div class="pick%s"><div class="hit" onclick="mainmenu.pick_char(\'%s\')"><span class="name">%s</span>' ..
			'<span class="meta">last played %s</span></div><span class="acts">%s</span></div>',
			sel_char == c.name and " selected" or "", c.name, esc(c.name), esc(c.modified), del_button("character", c.name))
	end
	if #rows == 0 then rows[1] = '<div class="pick"><span class="meta">No characters yet: make one below.</span></div>' end
	doc:GetElementById(id).inner_rml = table.concat(rows)
end

local function build_play()
	build_characters("characters")
	local rows = {}
	if new_world then
		rows[#rows + 1] = string.format(
			'<div class="pick%s"><div class="hit" onclick="mainmenu.pick_world(\'%s\')"><span class="name">%s</span>' ..
			'<span class="meta">new · seed %s · made when you play</span></div></div>',
			sel_world == new_world.name and " selected" or "", new_world.name, esc(new_world.name),
			new_world.seed == "" and "random" or esc(new_world.seed))
	end
	for _, w in ipairs(saves.worlds) do
		if w.playable then
			rows[#rows + 1] = string.format(
				'<div class="pick%s"><div class="hit" onclick="mainmenu.pick_world(\'%s\')"><span class="name">%s</span>' ..
				'<span class="meta">seed %s · day %d, %s · saved %s</span></div><span class="acts">%s</span></div>',
				sel_world == w.name and " selected" or "", w.name, esc(w.name), esc(w.seed), w.day, hour_text(w.hour),
				esc(w.modified), del_button("world", w.name))
		else
			rows[#rows + 1] = string.format(
				'<div class="pick outdated"><span class="name">%s</span><span class="meta">seed %s · saved %s</span>' ..
				'<span class="why">%s</span><span class="acts">' ..
				'<button class="small" onclick="mainmenu.regenerate(\'%s\')">Regenerate</button> %s</span></div>',
				esc(w.name), esc(w.seed), esc(w.modified), esc(w.why), w.name, del_button("world", w.name))
		end
	end
	if #rows == 0 then rows[1] = '<div class="pick"><span class="meta">No worlds yet: make one below.</span></div>' end
	doc:GetElementById("worlds").inner_rml = table.concat(rows)

	local ready = sel_char ~= nil and sel_world ~= nil
	doc:GetElementById("btn-play"):SetClass("hidden", not ready)
end

local function field(id) return Element.As.ElementFormControlInput(doc:GetElementById(id)) end

local function build_join()
	build_characters("join-characters")
	doc:GetElementById("btn-join"):SetClass("hidden", calling or not sel_char)
	doc:GetElementById("btn-join-stop"):SetClass("hidden", not calling)
	local c = doc:GetElementById("calling")
	c:SetClass("hidden", not calling)
	c.inner_rml = calling and esc("Calling " .. field("address").value) or ""
end

local function rebuild()
	refresh()
	if screen == "main" then build_main() elseif screen == "play" then build_play() else build_join() end
end

function mainmenu.init(ctx)
	doc = ctx:LoadDocument("game/ui/mainmenu.rml")
	if not doc then
		engine.log("mainmenu: could not load game/ui/mainmenu.rml")
		return false
	end
	return true
end

function mainmenu.is_open() return open end

function mainmenu.show(name)
	for _, s in ipairs{"main", "play", "join"} do
		doc:GetElementById("screen-" .. s):SetClass("hidden", s ~= name)
	end
	doc:GetElementById("panel"):SetClass("wide", name ~= "main")
	screen = name
	confirm = nil
	if name == "join" then
		saves = engine.saves()
		if field("address").value == "" then field("address").value = saves.join_address end
		if field("password").value == "" then field("password").value = saves.join_password end
		if have_char(saves.join_character) then sel_char = saves.join_character end
	end
	rebuild()
	-- Why they are back here is said once.
	if name == "join" and saves.message ~= "" and not said_why then say(saves.message) end
	said_why = true
end

function mainmenu.open()
	if open or not doc then return end
	open = true
	engine.set_paused(true)
	engine.capture_mouse(false)
	doc:Show()
	local f = doc:GetElementById("friends")
	if engine.saves().friends then f:SetAttribute("checked", "") else f:RemoveAttribute("checked") end
	mainmenu.show("main")
	said_why = false
end

local function close()
	open = false
	doc:Hide()
	engine.set_paused(false)
	engine.capture_mouse(true)
end

-- Esc: back out of the play screen; at the top there is nothing to resume.
function mainmenu.back()
	if pending then return end
	-- Options, opened from here, is the pause menu's screen: its Back brings
	-- this one back.
	if menu.is_open() then menu.back() return end
	if calling then mainmenu.join_stop() return end
	if screen ~= "main" then mainmenu.show("main") end
end

function mainmenu.options()
	doc:Hide()
	menu.open_options(function() doc:Show() mainmenu.show("main") end)
end

function mainmenu.pick_char(name) sel_char = name confirm = nil dirty = true end
function mainmenu.pick_world(name) sel_world = name confirm = nil dirty = true end

local enter_pending
local answered

-- Every frame (game.on_update): what a click asked for.
function mainmenu.update()
	if pending then
		pending.frames = pending.frames - 1
		if pending.frames <= 0 then enter_pending() end
		return
	end
	if open and calling then answered(engine.joining()) end
	if open and dirty then
		dirty = false
		rebuild()
	end
end

function mainmenu.new_character(id)
	local el = doc:GetElementById(id or "new-char")
	local name = clean(el:GetAttribute("value"))
	if name == "" then say("Give the character a name") return end
	if have_char(name) then say("There is already a character called " .. name) return end
	new_char = name
	sel_char = name
	el:SetAttribute("value", "")
	say("")
	dirty = true
end

function mainmenu.new_world()
	local el = doc:GetElementById("new-world")
	local name = clean(el:GetAttribute("value"))
	if name == "" then say("Give the world a name") return end
	if find_world(name) then say("There is already a world called " .. name) return end
	local seed = (doc:GetElementById("new-seed"):GetAttribute("value") or ""):gsub("^%s+", ""):gsub("%s+$", "")
	new_world = {name = name, seed = seed}
	sel_world = name
	el:SetAttribute("value", "")
	doc:GetElementById("new-seed"):SetAttribute("value", "")
	say("")
	dirty = true
end

function mainmenu.delete(kind, name)
	local key = kind .. ":" .. name
	if confirm ~= key then
		confirm = key
		dirty = true
		return
	end
	confirm = nil
	local err = engine.delete_save(kind, name)
	if err ~= "" then say(err) else say(name .. " moved to build/saves/trash") end
	dirty = true
end

function mainmenu.regenerate(name)
	local err = engine.regenerate(name)
	if err ~= "" then say(err) return end
	sel_world = name
	say(name .. " is a fresh world from the same seed; the old one is kept beside it")
	dirty = true
end

local function play(world, character, create, seed, friends)
	if pending then return end
	say("")
	pending = {frames = kLoadingFrames,
		ask = {world = world, character = character, create = create, seed = seed or "", friends = friends}}
	loading.hold(true)
end

-- "relaunch" leaves the loading screen up: this process is on its way out, and
-- the next one's window opens on the same picture (engine/ui/splash.h).
function enter_pending()
	local ask = pending.ask
	pending = nil
	if not ask then engine.join_enter() return end     -- the loading screen stays up: as below
	local r = engine.play(ask)
	if r == "" then
		new_char, new_world = nil, nil
		close()
	elseif r ~= "relaunch" then
		loading.hold(false)
		say(r)
	end
end

function mainmenu.play()
	if not (sel_char and sel_world) then return end
	local creating = new_world ~= nil and sel_world == new_world.name
	play(sel_world, sel_char, creating, creating and new_world.seed or "",
		doc:GetElementById("friends"):HasAttribute("checked"))
end

function mainmenu.continue()
	play(saves.last_world, saves.last_character, false, "", saves.friends)
end

-- JOINING: called from here, and gone into once they are welcome.
function mainmenu.join()
	if calling or pending or not sel_char then return end
	local err = engine.join(field("address").value, sel_char, field("password").value)
	say(err)
	calling = err == ""
	dirty = true
end

function mainmenu.join_stop()
	engine.join_stop()
	calling = false
	say("")
	dirty = true
end

function mainmenu.address_typed(event)
	if event.parameters["linebreak"] then mainmenu.join() end     -- Enter
end

-- What has come of it: "calling" still, "welcome", or why not.
function answered(word)
	if word == "calling" then return end
	calling = false
	dirty = true
	if word ~= "welcome" then say(word) return end
	pending = {frames = kLoadingFrames}
	loading.hold(true)
end

return mainmenu
