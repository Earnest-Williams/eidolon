local function pair(a: number)
    return function(b: number) return a + b end
end
local values = {9, 16, 25}
local total = 0
for _, square in ipairs(values) do
    total += math.sqrt(square)
end
local text = string.format("%.1f", total)
assert(text == "12.0")
assert(math.abs(math.sin(math.pi / 2) - 1) < 1e-12)
assert(math.abs(math.log(8) / math.log(2) - 3) < 1e-12)
assert(tonumber("2a", 16) == 42)
for i = 1, 3000 do
    local t = {i, i + 1, i + 2}
    assert(t[3] == i + 2)
end
local x = tonumber(text)
return pair(x)(30)
