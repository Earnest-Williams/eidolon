local parts = {}
for i = 1, 20000 do parts[#parts + 1] = string.format("%d:%s", i, tostring(i * 3)) end
local joined = table.concat(parts, ",")
local n = 0
for w in string.gmatch(joined, "%d+:") do n = n + 1 end
print("bench strings", #joined, n)
