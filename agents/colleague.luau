assert(conversation and model, "colleague requires model and conversation grants")

local id = assert(conversation.open("colleague"))
local cursor = 0
local pending = {}
local history = {}
local system = "You are Eidolon's colleague. Reply briefly in plain text. You cannot execute commands."
local notice = "[colleague] "
local attempts = 3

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
    elseif row.author == "agent" and #pending > 0 then
        -- An agent entry answers the oldest unanswered operator entry.
        -- A notice closes it without becoming model history.
        local question = table.remove(pending, 1)
        if string.sub(row.text, 1, #notice) ~= notice then
            remember("user", question)
            remember("assistant", row.text)
        end
    end
    -- An agent entry with nothing pending was written by another
    -- program; it is not ours to answer or remember.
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

local failures = 0
while true do
    while read(0) do
    end
    if #pending == 0 then
        failures = 0
        read(250)
    else
        local answer, err = request(pending[1])
        if answer and #answer > 0 then
            failures = 0
            assert(conversation.append(id, fit(answer)))
        else
            failures += 1
            if failures >= attempts then
                -- Say so in the conversation instead of retrying forever in silence.
                failures = 0
                local why = err or "the model returned an empty reply"
                assert(conversation.append(id, fit(notice .. "No answer after " .. attempts .. " attempts: " .. why .. ".")))
            else
                read(1000)
            end
        end
    end
end
