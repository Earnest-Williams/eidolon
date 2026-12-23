local s = 0
for i = 1, 400000 do s = s + i % 7 end
local t = {}
for i = 1, 100000 do t[i] = i * 2 end
local u = 0
for i = 1, #t do u = u + t[i] end
local m = {}
for i = 1, 20000 do m["k" .. i] = i end
local v = 0
for k, x in pairs(m) do v = v + x end
print("bench compute", s, u, v)
