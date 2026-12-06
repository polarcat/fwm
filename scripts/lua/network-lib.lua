--------------------------------------------------------------------------------
--
-- Network helpers.
--
--------------------------------------------------------------------------------

local network = {}

local lfs = require("lfs")

--------------------------------------------------------------------------------
--
-- Local helpers.
--
--------------------------------------------------------------------------------
local function file_exists(path)
	return lfs.attributes(path)
end

local function match_entry(dir, expr)
	for name in lfs.dir(dir) do
		if name ~= "." and name ~= ".." and name:match(expr) then
			return true, name
		end
	end

	return false, nil
end

local function validate_wired_interface(iface)
	if not iface then
		return false
	elseif iface == "net" then
		return false
	elseif iface == "lo" then
		return false
	elseif iface:match("^docker.*$") then
		return false
	elseif file_exists("/sys/class/net/" .. iface .. "/wireless") then
		return false
	elseif match_entry("/sys/class/net/" .. iface, ".*docker.*") then
		return false
	else
		if file_exists("/sys/class/net/" .. iface, "/device") then
			return true
		else
			return false
		end
	end
end

local function validate_wireless_interface(iface)
	if not iface then
		return false
	elseif file_exists("/sys/class/net/" .. iface .. "/wireless") then
		if file_exists("/sys/class/net/" .. iface, "/device") then
			return true
		else
			return false
		end
	end
end

--------------------------------------------------------------------------------
--
-- Public API.
--
--------------------------------------------------------------------------------
function network.iface_route_present(name)
	local file = io.open("/proc/net/route", "r")

	if not file then
		return false
	end

	file:read("*l")
	for line in file:lines() do
		local iface, dest = line:match("^(%S+)%s+(%S+)")
		-- If destination check is needed then compare dest to 00000000
		if iface == name then
			file:close()
			return true
		end
	end
	file:close()

	return false
end

function network.get_wired_interfaces()
	local ifaces = {}
	for iface in lfs.dir("/sys/class/net/") do
		if iface ~= "." and iface ~= ".." and iface ~= "..." then
			if validate_wired_interface(iface) then
				table.insert(ifaces, iface)
			end
		end
	end

	return ifaces
end

function network.get_wireless_interfaces()
	local ifaces = {}
	for iface in lfs.dir("/sys/class/net/") do
		if iface ~= "." and iface ~= ".." and iface ~= "..." then
			if validate_wireless_interface(iface) then
				table.insert(ifaces, iface)
			end
		end
	end

	return ifaces
end

return network
