local directions = {n = {0, -1}, s = {0, 1}, w = {-1, 0}, e = {1, 0}}

local function new(seed)
    return {
        x = 2, y = 2, hp = 2, key = false, won = false, turns = 0,
        foe = true, trap = true,
        rockX = 5 + seed % 2, rockY = 3 + math.floor(seed / 2) % 2,
    }
end

local function wall(g, x, y)
    return x < 2 or x > 6 or y < 2 or y > 5 or (x == g.rockX and y == g.rockY)
end

local function step(g, direction)
    if g.won or g.hp == 0 then return "over" end
    local d = directions[direction]
    if not d then return "invalid" end
    g.turns += 1
    local x, y = g.x + d[1], g.y + d[2]
    if wall(g, x, y) then return "wall" end
    if x == 2 and y == 4 and not g.key then return "locked" end
    if x == 4 and y == 3 and g.foe then
        g.hp -= 1
        g.foe = false
        return g.hp == 0 and "dead" or "combat"
    end
    g.x, g.y = x, y
    if x == 5 and y == 2 and g.trap then
        g.trap = false
        g.hp -= 1
        return g.hp == 0 and "dead" or "trap"
    end
    if x == 4 and y == 2 and not g.key then
        g.key = true
        return "key"
    end
    if x == 2 and y == 4 then
        g.won = true
        return "win"
    end
    return "move"
end

local function draw(g)
    local rows = {}
    for y = 1, 6 do
        local row = {}
        for x = 1, 7 do
            local tile = "."
            if g.x == x and g.y == y then tile = "@"
            elseif wall(g, x, y) then tile = "#"
            elseif x == 2 and y == 4 then tile = ">"
            elseif x == 4 and y == 2 and not g.key then tile = "k"
            elseif x == 4 and y == 3 and g.foe then tile = "g"
            elseif x == 5 and y == 2 and g.trap then tile = "^"
            end
            row[x] = tile
        end
        rows[y] = table.concat(row)
    end
    return table.concat(rows, "\n")
end

local function status(g)
    local outcome = g.won and "won" or (g.hp == 0 and "dead" or "alive")
    return string.format("%s hp=%d key=%d pos=%d,%d turns=%d",
        outcome, g.hp, g.key and 1 or 0, g.x, g.y, g.turns)
end

local function turn(g, direction)
    local event = step(g, direction)
    print(draw(g))
    return event, status(g)
end

local function play(seed, moves, headless)
    local g, events = new(seed), {}
    for i = 1, #moves do
        local direction = moves:sub(i, i)
        events[i] = step(g, direction)
        if not headless then print(draw(g)) end
    end
    return table.concat(events, ",") .. " | " .. status(g)
end

rogue = {new = new, draw = draw, turn = turn, play = play}
