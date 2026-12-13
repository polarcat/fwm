local sys = dofile(os.getenv("FWM_HOME") .. "/scripts/lua/system-lib.lua")
local menu = sys.load_library("menulib-lua")

local function show_tags_menu(menu, win)
	local menu_items = { "\a\t\t\n", "\n" }
	local tags_dir = os.getenv("FWM_HOME") .. "/screens/0/tags"
	for tag_id in lfs.dir(tags_dir) do
		if tag_id ~= "." and tag_id ~= ".." then
			local path = tags_dir .. "/" .. tag_id .. "/name"
			local file = io.open(path, "r")
			if file then
				local tag_name = file:read("*l")
				file:close()
				table.insert(menu_items, "\a\t"
					.. tag_name
					.. "\t"
					.. tag_id
					.. "\n")
			end
		end
	end

	if not menu_items then
		return
	end

	local res = menu.run(sys.config, menu_items)
	if not res then
		return
	end

	local fields = {}
	for field in res:gmatch("[^\t\n]+") do
		fields[#fields + 1] = field
	end

	sys.run_wm_cmd("retag-window " .. win .. " " .. fields[3])
end

function start()
	local menu_items = {
		"\a\t\n",
		"\n",
		"\a\tmove\n",
		"\a\tpin\n",
		"\a\tretag\n",
		"\a\texpand\n",
		"\a\tcenter\n",
		"\a\tflag\n",
		"\n",
		"\a" .. sys.colored("", 0xc32d2d, nil, { hole = sys.config.bg })
			.. "\tclose\n",
		"\n",
	}

	local win = sys.get_wm_env("current-window")
	if not win then
		return
	end

	if not menu then
		return
	end

	sys.config.name = "window-menu"
	sys.config.selfg = 0x000000
	sys.config.selbg = 0x90ae2b
	sys.config.sepbg = 0x202020
	sys.config.color = 1

	local selection = menu.run(sys.config, menu_items)
	if not selection then
		return
	end

	local fields = {}
	for field in selection:gmatch("[^\t\n]+") do
		fields[#fields + 1] = field
	end

	if not fields then
		return
	end

	if fields[2] == "move" then
		sys.run_wm_cmd("move-window " .. win)
	elseif fields[2] == "pin" then
		sys.run_wm_cmd("pin-window " .. win)
	elseif fields[2] == "retag" then
		show_tags_menu(menu, win)
	elseif fields[2] == "expand" then
		sys.run_wm_cmd("expand-window " .. win)
	elseif fields[2] == "center" then
		sys.run_wm_cmd("center-window " .. win)
	elseif fields[2] == "flag" then
		sys.run_wm_cmd("flag-window " .. win)
	elseif fields[2] == "close" then
		sys.run_wm_cmd("close-window " .. win)
	end
end
