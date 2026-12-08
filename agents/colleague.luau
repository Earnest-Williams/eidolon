assert(conversation and model, "colleague requires model and conversation grants")

local id = assert(conversation.open("colleague"))
local cursor = 0
local pending = {}
local history = {}
local system = "You are Eidolon's colleague. Reply briefly in plain text. You cannot execute commands."

local function remember(role, text)
    table.insert(history, { role = role, content = text })
    while #history > 6 do
        table.remove(history, 1)
        table.remove(history, 1)
    end
end

local function read(poll)
    local row, err = conversation.read(id, cursor, poll)
    assert(not err, err)
    if not row then
        return false
    end
    cursor = row.sequence
    if row.author == "operator" then
        table.insert(pending, row.text)
    else
        local question = assert(table.remove(pending, 1), "agent entry without an operator entry")
        remember("user", question)
        remember("assistant", row.text)
    end
    return true
end

local function request(question)
    local messages = { { role = "system", content = system } }
    local size = 1 + 3 + #system + 3 + #question
    local first = #history + 1
    for i = #history - 1, 1, -2 do
        local pair = 6 + #history[i].content + #history[i + 1].content
        if size + pair > 4096 then
            break
        end
        size += pair
        first = i
    end
    for i = first, #history do
        table.insert(messages, history[i])
    end
    table.insert(messages, { role = "user", content = question })
    return model.complete(messages)
end

local function fit(reply)
    if #reply <= 2048 then
        return reply
    end
    local n = 2048
    while n > 0 do
        local nextByte = string.byte(reply, n + 1)
        if nextByte < 128 or nextByte >= 192 then
            break
        end
        n -= 1
    end
    return string.sub(reply, 1, n)
end

while true do
    while read(0) do
    end
    if #pending == 0 then
        read(250)
    else
        local answer = request(pending[1])
        if answer and #answer > 0 then
            assert(conversation.append(id, fit(answer)))
        else
            read(1000)
        end
    end
end
