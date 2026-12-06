local calendar = {}

local sys = dofile(os.getenv("FWM_HOME") .. "/scripts/lua/system-lib.lua")

--------------------------------------------------------------------------------
--
-- Local functions.
--
--------------------------------------------------------------------------------

local function make_calendar()
	local ok, how, rc = os.execute("ncal")
	local cmd

	if rc == 0 then
		cmd = "ncal -M -w -A 11"
	else
		cmd = "cal -v -m -w -n 12"
	end

	local pipe = io.popen(cmd, "r")
	if not pipe then
		return nil
	end

	local info = { "\a\t\t\t\n\n" }
	local i = 0
	for line in pipe:lines() do
		if i == 0 then
			table.insert(info, "\t\t\t" .. line .. "\n")
		else
			table.insert(info, "\t\t\t" .. line .. "\n")
		end

		if line:find("Su") ~= nil then
			table.insert(info, "\n")
		end

		i = i + 1
	end

	pipe:close()

	return info
end

local function show_calendar(menu)
	local list = make_calendar()
	if list then
		sys.hide_searchbar()
		menu.run(sys.config, list)
        end
end

--------------------------------------------------------------------------------
--
-- Public API.
--
--------------------------------------------------------------------------------

-- As a submenu.
function calendar.start_menu(menu)
	show_calendar(menu)
end

-- As a standalone menu.
function start()
        show_calendar(sys.load_library("menulib-lua"))
end

return calendar
