-- The frame profile (F2, game/ui/profile.rml): where a frame's time goes.
--
-- F2 steps through SYSTEMS (the GPU's passes gathered into what a player
-- would call them -- grass, trees, shadows, the sea -- and the CPU's work
-- in the window loop), every PASS and every CPU lap as the engine names
-- them, and off. The engine times nothing until this is open
-- (engine.set_profile), and what it costs while open is shown: the GPU's
-- passes are measured one window in two with a barrier between each, so
-- their sum is a little more than the frame they come from.
--
-- What a system IS lives here, in GROUPS, because it is presentation: a new
-- pass the engine marks shows under its own name until it is given a group.
--
-- THE ROWS ARE BUILT ONCE PER MODE and only their text and bar widths are
-- touched after that, and only where they changed (the HUD's rule). The
-- first version rebuilt the whole panel's markup twice a second, and the
-- readout cost more than most of what it measured: the UI's own draw went
-- from 0.3 to 2.2 ms a frame, with a 35 ms hitch each time it refreshed.

local widgets = require("widgets")

profile = {}

local doc
local mode = 0            -- 0 off, 1 systems, 2 passes
local since = 0
local last = {}           -- element id (and property) -> what it shows
local kGpuRows = {14, 26} -- by mode
local kCpuRows = {8, 22}

-- A pass's mark name (renderer.cpp, tree_renderer.cpp, foliage_renderer.cpp,
-- near_field.cpp) to the system it belongs to. First match wins; prefixes.
local GROUPS = {
	{"chunk meshing", "Terrain meshing (streaming)"},
	{"terrain prepass", "Terrain"},
	{"terrain", "Terrain"},
	{"rocks", "Rocks"},
	{"trees", "Trees"},
	{"shadow c", "Sun shadows (cascades)"},
	{"shadows (rest)", "Sun shadows (cascades)"},
	{"light face", "Local lights (clusters, shadow faces)"},
	{"local lights", "Local lights (clusters, shadow faces)"},
	{"trample", "Grass and bushes"},
	{"foliage", "Grass and bushes"},
	{"undergrowth", "Grass and bushes"},
	{"far shadow", "Heightfield GI and far shadow"},
	{"heightfield GI", "Heightfield GI and far shadow"},
	{"near field", "Near field (underground light)"},
	{"build lightmap", "Building light (surface cache)"},
	{"built pieces", "Built pieces"},
	{"build ghost", "Built pieces"},
	{"particles", "Particles (sparks, flames, smoke)"},
	{"ambient field", "Pollen and ambient motes"},
	{"props", "Props (mushrooms, drops, forage)"},
	{"forage", "Props (mushrooms, drops, forage)"},
	{"characters", "Characters and creatures"},
	{"splats", "Blood splats"},
	{"ocean detail", "Sea ripples and canopy map"},
	{"sea", "Sea"},
	{"underwater", "Sea"},
	{"atmosphere", "Sky and atmosphere"},
	{"mist", "Mist (froxels)"},
	{"clouds", "Clouds"},
	{"AO", "Ambient occlusion"},
	{"composite", "Composite (contact shadows, haze, puddles)"},
	{"rain", "Rain and lightning"},
	{"lightning", "Rain and lightning"},
	{"TAA", "TAA"},
	{"exposure", "Exposure and tonemap"},
	{"depth of field", "Depth of field"},
	{"scene clears", "Frame setup"},
	{"UI", "UI and map"},
}

-- The CPU's laps that are WAITING rather than working: the frame's own
-- budget is what is left after them.
local WAITS = {["wait for the GPU"] = true, ["present (vsync)"] = true, ["present"] = true}

local function group_of(name)
	for _, g in ipairs(GROUPS) do
		if name:sub(1, #g[1]) == g[1] then return g[2] end
	end
	return name
end

-- Sets an element's content when it differs from what it showed.
local function set(id, rml)
	if last[id] == rml then return end
	last[id] = rml
	local el = doc:GetElementById(id)
	if el then el.inner_rml = rml end
end

local function set_width(id, frac)
	local v = string.format("%.0f%%", math.max(0, math.min(1, frac)) * 100)
	local key = id .. ".w"
	if last[key] == v then return end
	last[key] = v
	local el = doc:GetElementById(id)
	if el then el.style.width = v end
end

local function set_class(id, cls, on)
	local key = id .. "." .. cls
	if last[key] == on then return end
	last[key] = on
	local el = doc:GetElementById(id)
	if el then el:SetClass(cls, on) end
end

local function row_rml(id)
	return string.format(
		'<div class="prow" id="%s"><div class="bar" id="%s-b"></div><div class="name" id="%s-n"></div>' ..
		'<div class="ms" id="%s-m"></div><div class="mx" id="%s-x"></div></div>', id, id, id, id, id)
end

-- The panel's skeleton for this mode: the head, then fixed rows.
local function build()
	last = {}
	local out = {
		'<div class="head" id="h1"></div>',
		'<div class="head" id="h2"></div>',
		'<div class="head" id="h3"></div>',
		'<div class="sec" id="gs"></div>',
	}
	for i = 1, kGpuRows[mode] do out[#out + 1] = row_rml("g" .. i) end
	out[#out + 1] = '<div class="sec">CPU (ms mean / worst)</div>'
	for i = 1, kCpuRows[mode] do out[#out + 1] = row_rml("c" .. i) end
	out[#out + 1] = '<div class="note">F2: by system, every pass, off. GPU bars: share of the passes\' sum; CPU bars: of the frame.</div>'
	doc:GetElementById("body").inner_rml = table.concat(out)
	doc:GetElementById("mode").inner_rml = mode == 1 and "by system -- F2 for every pass" or "every pass -- F2 to close"
end

local function fill_row(id, name, ms, max, frac, class)
	if not name then
		set_class(id, "hidden", true)
		return
	end
	set_class(id, "hidden", false)
	set(id .. "-n", widgets.escape(name))
	set(id .. "-m", string.format("%.2f", ms))
	set(id .. "-x", max and string.format("%.2f", max) or "")
	set_width(id .. "-b", frac)
	set_class(id .. "-b", "hot", class == "hot")
	set_class(id .. "-b", "cpu", class == "cpu")
	set_class(id .. "-b", "wait", class == "wait")
end

local function sorted(list)
	table.sort(list, function(a, b) return a.ms > b.ms end)
	return list
end

local function render(p)
	if not p.ready then
		set("h1", "Measuring...")
		return
	end
	-- What the CPU spends working, and what it spends waiting.
	local busy, wait = 0, 0
	for _, r in ipairs(p.cpu) do
		if WAITS[r.name] then wait = wait + r.ms else busy = busy + r.ms end
	end
	local budget = 1000 / 60
	local function cls(ms, slack) return ms <= budget * slack and "good" or (ms <= budget * 1.3 and "warn" or "bad") end
	set("h1", string.format('<span class="%s">%.0f fps</span>  %.2f ms, worst %.2f  %dx%d%s',
		cls(p.frame_ms, 1.03), p.fps, p.frame_ms, p.frame_max_ms, p.width, p.height, p.vsync and "  vsync" or ""))
	set("h2", string.format('GPU <span class="%s">%.2f ms</span>  (passes serialised %.2f)',
		cls(p.gpu_ms, 1.0), p.gpu_ms, p.gpu_serial_ms))
	local bound
	if p.gpu_ms > busy and p.gpu_ms > budget * 0.95 then bound = "GPU-bound"
	elseif busy > p.gpu_ms and busy > budget * 0.95 then bound = "CPU-bound"
	elseif p.vsync then bound = "held to the display"
	else bound = "under budget" end
	set("h3", string.format('CPU <span class="%s">%.2f ms</span> working, %.2f waiting  -- %s',
		cls(busy, 1.0), busy, wait, bound))

	-- The GPU, by system or by pass.
	local gpu = {}
	if mode == 1 then
		local by = {}
		for _, r in ipairs(p.gpu) do
			if r.name ~= "(frame end)" then
				local g = group_of(r.name)
				local e = by[g]
				if not e then
					e = {name = g, ms = 0, max = 0}
					by[g] = e
					gpu[#gpu + 1] = e
				end
				e.ms = e.ms + r.ms
				e.max = e.max + r.max   -- an upper bound: the parts' worst frames need not coincide
			end
		end
	else
		for _, r in ipairs(p.gpu) do
			if r.name ~= "(frame end)" then gpu[#gpu + 1] = {name = r.name, ms = r.ms, max = r.max} end
		end
	end
	sorted(gpu)
	set("gs", mode == 1 and "GPU by system (ms mean / worst)" or "GPU by pass (ms mean / worst)")
	local scale = math.max(p.gpu_serial_ms, 0.001)
	local n = kGpuRows[mode]
	for i = 1, n do
		local r = gpu[i]
		if r and i == n and #gpu > n then
			local rest = 0
			for k = n, #gpu do rest = rest + gpu[k].ms end
			fill_row("g" .. i, string.format("%d more", #gpu - n + 1), rest, nil, rest / scale, "")
		elseif r then
			fill_row("g" .. i, r.name, r.ms, r.max, r.ms / scale, r.ms >= 1.0 and "hot" or "")
		else
			fill_row("g" .. i, nil)
		end
	end

	-- The CPU: the heaviest first by system, the loop's own order by pass.
	local cpu = {}
	for _, r in ipairs(p.cpu) do
		if mode == 2 or r.ms >= 0.02 then cpu[#cpu + 1] = r end
	end
	if mode == 1 then sorted(cpu) end
	local cscale = math.max(p.frame_ms, 0.001)
	for i = 1, kCpuRows[mode] do
		local r = cpu[i]
		if r then
			fill_row("c" .. i, r.name, r.ms, r.max, r.ms / cscale, WAITS[r.name] and "wait" or "cpu")
		else
			fill_row("c" .. i, nil)
		end
	end
end

function profile.init(ctx)
	doc = ctx:LoadDocument("game/ui/profile.rml")
	if not doc then
		engine.log("profile: could not load game/ui/profile.rml")
		return false
	end
	return true
end

function profile.is_shown() return mode ~= 0 end

-- Off, by system, every pass, off.
function profile.cycle()
	if not doc then return end
	mode = (mode + 1) % 3
	if mode == 0 then
		doc:Hide()
		engine.set_profile(false)
		return
	end
	engine.set_profile(true)
	build()
	since = 1
	doc:Show()
end

function profile.update(dt)
	if mode == 0 or not doc then return end
	since = since + dt
	if since < 0.5 then return end
	since = 0
	render(engine.profile())
end
