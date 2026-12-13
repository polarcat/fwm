local tags = {}

local lfs = require("lfs")

local sys = dofile(os.getenv("FWM_HOME") .. "/scripts/lua/system-lib.lua")

--------------------------------------------------------------------------------
--
-- Local functions.
--
--------------------------------------------------------------------------------

local function find_free_tag_id(scr)
	local base = os.getenv("FWM_HOME") .. "/screens/" .. scr .. "/tags/"
	for i = 0, 255 do
		local path = base .. i
		local attr = lfs.attributes(path)
		if not attr then
			return i
		end
	end

	return -1
end

-- Tag ids in panel order: as listed in tags/.order, then the rest by number,
-- the same way fwm orders them.
local function sorted_tag_ids(scr, ids)
	local rank = {}
	local n = 0
	local path = os.getenv("FWM_HOME") .. "/screens/" .. scr .. "/tags/.order"
	local file = io.open(path, "r")

	if file then
		for line in file:lines() do
			local id = tonumber(line:match("^%s*(%d+)"))
			if id and not rank[id] then
				rank[id] = n
				n = n + 1
			end
		end
		file:close()
	end

	table.sort(ids, function(a, b)
		local ra = rank[a] or n + a
		local rb = rank[b] or n + b
		return ra < rb
	end)

	return ids
end

local function show_create_menu(menu, scr)
	local tag = find_free_tag_id(scr)
	if tag < 0 then
		return
	end

	local path = os.getenv("FWM_HOME")
		.. "/screens/" .. scr
		.. "/tags/" .. tag

	local menu_items = {
		"\tCreate tag\t\n",
	}

	local selection, input = menu.run(sys.config, menu_items)
	if not input or input == "_" then
		return
	end

	lfs.mkdir(path)

	sys.write_file(path .. "/name", input)
	sys.run_wm_cmd("refresh-panel " .. scr)
end

local function show_rename_menu(menu, scr, tag, name)
	local path = os.getenv("FWM_HOME")
		.. "/screens/" .. scr
		.. "/tags/" .. tag
		.. "/name"

	local menu_items = {
		"\tRename tag '" .. name .. "'\t\n",
	}

	local selection, input = menu.run(sys.config, menu_items)
	if not input or input == "_" then
		return
	end

	sys.write_file(path, input)
	sys.run_wm_cmd("refresh-panel " .. scr)
end

-- Drop deleted tag from tags/.order, otherwise new tag which reuses its id
-- would take its old position instead of going to the end.
local function forget_tag_order(scr, tag)
	local path = os.getenv("FWM_HOME") .. "/screens/" .. scr .. "/tags/.order"
	local file = io.open(path, "r")
	if not file then
		return
	end

	local lines = {}
	for line in file:lines() do
		if tonumber(line:match("^%s*(%d+)")) ~= tonumber(tag) then
			table.insert(lines, line)
		end
	end
	file:close()

	file = io.open(path .. ".tmp", "w")
	if not file then
		return
	end

	file:write(table.concat(lines, "\n"), #lines > 0 and "\n" or "")
	file:close()
	os.rename(path .. ".tmp", path)
end

local function delete_tag(scr, tag)
	local path = os.getenv("FWM_HOME")
		.. "/screens/" .. scr
		.. "/tags/" .. tag


	sys.rmdir(path)
	forget_tag_order(scr, tag)
	sys.run_wm_cmd("refresh-panel " .. scr)
end

local function show_edit_menu(menu)
	local taginfo = sys.get_wm_env("current-tag")
	local scr, tag, count, name =
		taginfo:match("^(%S+)%s+(%S+)%s+(%S+)%s+(%S+)$")

	if not scr or not tag or not count or not name then
		return
	end

	local menu_items = {
		"\a\t\n",
		"\a\tcreate\n",
		"\a\trename\n",
		"\a\tmove left\n",
		"\a\tmove right\n",
	}

	if count == "0" then
		table.insert(menu_items, "\a\tdelete '" .. name .. "'\n")
	end

	local selection, input = menu.run(sys.config, menu_items)
	if not selection then
		return
	end

	local fields = {}
	for field in selection:gmatch("[^\t\n]+") do
		fields[#fields + 1] = field
	end

	if not fields and not input then
		return
	end

	if fields[2] == "create" then
		show_create_menu(menu, scr)
		return
	elseif fields[2] == "rename" then
		show_rename_menu(menu, scr, tag, name)
		return
	elseif fields[2] == "move left" then
		sys.run_wm_cmd("move-tag " .. scr .. " " .. tag .. " left")
		return
	elseif fields[2] == "move right" then
		sys.run_wm_cmd("move-tag " .. scr .. " " .. tag .. " right")
		return
	elseif fields[2] and fields[2]:match("^delete ") then -- "delete '<name>'"
		delete_tag(scr, tag)
		return
	end

	if not input then
		return
	end

	if input:match("^c" ) then
		show_create_menu(menu, scr)
	elseif input:match("^r" ) then
		show_rename_menu(menu, scr, tag, name)
	elseif input:match("^d" ) then
		delete_tag(scr, tag)
	end
end

local function show_menu(menu)
	local menu_items = { "\a\t\t\n", "\n" }
	local tags_dir = os.getenv("FWM_HOME") .. "/screens/0/tags"
	local ids = {}
	for tag_id in lfs.dir(tags_dir) do
		if tonumber(tag_id) then
			table.insert(ids, tonumber(tag_id))
		end
	end

	for _, tag_id in ipairs(sorted_tag_ids(0, ids)) do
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

	table.insert(menu_items, "\n")
	table.insert(menu_items, "\a\tedit tag\t\n")
	table.insert(menu_items, "\n")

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

	if fields[2] == "edit tag" then
		show_edit_menu(menu)
	elseif fields[3] then
		sys.run_wm_cmd("focus-tag " .. fields[3])
	end
end

--------------------------------------------------------------------------------
--
-- Public API.
--
--------------------------------------------------------------------------------

-- As a submenu.
function tags.start_menu(menu)
	show_menu(menu)
end

-- As a standalone menu.
function start()
	show_menu(sys.load_library("menulib-lua"))
end

return tags
