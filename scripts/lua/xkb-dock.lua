local sys = dofile(os.getenv("FWM_HOME") .. "/scripts/lua/system-lib.lua")

function get_params()
	return {
		name = "xkb-dock",
		icon = nil,
		text = "??",
		bg = sys.get_color("normal-bg"),
		fg = sys.get_color("normal-fg"),
	}
end

function spawn(cmd)
	sys.spawn(cmd)
end

function start(fd)
	local fg = sys.get_color("normal-fg")

	local pipe = io.popen("fwm-xkb", "r")
	if not pipe then
		print("[xkb-dock] Failed to start 'fwm-xkb'")
		return
	end

	for msg in pipe:lines() do
		msg = string.lower(msg):gsub("\n$", "")
		sys.write_fd(fd, "" .. "\t" .. fg .. "\t" .. msg)
	end

	pipe:close()
end
