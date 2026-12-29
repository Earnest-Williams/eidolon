-- Same editor module embedded in the ring-3 shell; no agent or emulator.
local Editor = ...
local function eq(actual, expected)
    assert(actual == expected, string.format("expected %q, got %q", tostring(expected), tostring(actual)))
end

for _, text in ipairs({"", "\n", "\n\n", "a", "a\n", "a\n\n", "\tutf8: \xC3\xA9\r\nlast"}) do
    eq(Editor.Document.new(text, 64):bytes(), text)
end
local d = Editor.Document.new("one\r\ntwo\nthree", 32)
assert(d:splice(2, 2, {"X", "Y"}))
eq(d:bytes(), "one\r\nX\nY\nthree")
assert(d:splice(1, 0, {"first"}))
assert(d:splice(3, 4, {}))
eq(d:bytes(), "first\none\r\nthree")
assert(not d:splice(1, 1, {string.rep("x", 33)}))
eq(d:bytes(), "first\none\r\nthree")
assert(d:splice(4, 3, {""}))
eq(d:bytes(), "first\none\r\nthree\n\n")
assert(d:splice(1, 4, {}))
eq(d:bytes(), "")

-- Exercise every splice range against a simple row-list reference, including
-- blank lines, an unterminated last row and insertion at either endpoint.
for _, original in ipairs({"", "\n", "a", "a\n", "a\n\nb", "\n\n", "a\n\n"}) do
    local source = Editor.Document.new(original, 64)
    local count = source:lineCount()
    local rows = count == 0 and {} or source:lineRange(1, count)
    for first = 1, count + 1 do
        for last = first - 1, count do
            for _, inserted in ipairs({{}, {""}, {"x"}, {"", "x"}, {"x", ""}}) do
                local expected = {}
                for i = 1, first - 1 do table.insert(expected, rows[i]) end
                for _, row in ipairs(inserted) do table.insert(expected, row) end
                for i = last + 1, count do table.insert(expected, rows[i]) end
                local text = table.concat(expected, "\n")
                if #expected > 0 and (source.eol or expected[#expected] == "") then text ..= "\n" end
                local trial = Editor.Document.new(original, 64)
                assert(trial:splice(first, last, inserted))
                eq(trial:bytes(), text)
                eq(trial:lineCount(), #expected)
                eq(Editor.Document.new(text, 64):lineCount(), #expected)
            end
        end
    end
end
local many = Editor.Document.new(string.rep("\n", 65536), 65536)
eq(many:lineCount(), 65536)
assert(many:splice(65536, 65536, {""}))
eq(#many:bytes(), 65536)
assert(not many:splice(65536, 65536, {"x"}))
eq(#many:bytes(), 65536)

-- A fake broker with an ordinary draft, exact read and publication boundary.
local function backend(initial)
    local state = {published = initial, generation = "1", begins = 0, discards = 0, writes = 0}
    local function visible() if state.active then return state.draft end; return state.published end
    local fs = {
        generation = function() return state.generation end,
        stat = function()
            if state.statError then error("denied") end
            local value = visible()
            if value ~= nil then return {kind = "file", size = #value} end
            return nil
        end,
        read = function(_, offset, n) return visible():sub(offset + 1, offset + n) end,
        begin = function()
            assert(not state.active, "draft already open")
            state.active = true; state.draft = state.published; state.begins += 1
        end,
        write = function(_, data) state.draft = data; state.writes += 1 end,
        write_at = function(_, offset, data)
            assert(not state.failWrite, "injected write failure")
            eq(offset, #state.draft)
            state.draft ..= data; state.writes += 1
        end,
        seal = function() assert(not state.failSeal, "seal refused"); state.sealed = true end,
        discard = function() state.active = false; state.draft = nil; state.discards += 1 end,
    }
    return state, fs
end

local state, fs = backend("old")
local file = Editor.file(fs, "source", 64, 4)
file.save("abcdefghij")
eq(state.draft, "abcdefghij"); eq(state.published, "old"); eq(state.writes, 3); assert(state.sealed)
state, fs = backend("old")
file = Editor.file(fs, "source", 64, 4)
state.active = true; state.draft = "unrelated"
assert(not pcall(file.save, "new")); eq(state.discards, 0); eq(state.draft, "unrelated")
state.active = false; state.published = "someone else's edit"
assert(not pcall(file.save, "new")); eq(state.discards, 1); eq(state.writes, 0)
state, fs = backend("old")
file = Editor.file(fs, "source", 64, 4)
state.failWrite = true
assert(not pcall(file.save, "new text")); eq(state.discards, 1); eq(state.published, "old")
state.failWrite = false; state.failSeal = true
assert(not pcall(file.save, "new")); eq(state.discards, 2)
state, fs = backend(nil)
file = Editor.file(fs, "source", 64, 4)
assert(file.base == nil); file.save(""); eq(state.draft, ""); assert(state.sealed)
state, fs = backend("x\0y")
assert(not pcall(Editor.file, fs, "source", 64, 4))
state, fs = backend(string.rep("x", 65))
assert(not pcall(Editor.file, fs, "source", 64, 4))
state.statError = true
assert(not pcall(Editor.file, fs, "source", 64, 4))

local function session(base, commands, maximum, fail)
    local out, saved, index = {}, nil, 0
    local file = {base = base, save = function(text) if fail then error("save failure") end; saved = text end}
    Editor.run({print = function(s) table.insert(out, s) end, read = function()
        index += 1; assert(index <= #commands, "editor consumed all commands")
        if commands[index] == false then return nil end
        return commands[index]
    end}, file, maximum or 64)
    return saved, table.concat(out, "\n")
end
local saved, out = session("old\nlast", {"p 1 2", "c 1", "--new", ".", "a 2", "..", "::cancel", ".", "q", "w"})
eq(saved, "--new\nlast\n.\n:cancel"); assert(out:find("Unsaved changes", 1, true))
assert(out:find("1  old", 1, true))
saved, out = session("keep", {"c 1", "drop", false, "w", ".", "q"})
assert(saved == nil and out:find("Input refused", 1, true))
saved, out = session("keep", {"c 1", "drop", ":cancel", "q"})
assert(saved == nil)
saved, out = session("keep", {"a 1", "five", ".", "q"}, 5)
assert(saved == nil and out:find("Edit exceeds", 1, true))
saved, out = session("keep", {"d 1", "w", "q!"}, 64, true)
assert(saved == nil and out:find("Save refused", 1, true))
saved, out = session("\27[2J\r\n", {"p", "w"})
assert(saved == nil and out:find("\\x1B[2J\\x0D", 1, true))
saved = session(nil, {"a", "print(42)", ".", "w"})
eq(saved, "print(42)\n")
return "Luau editor model, commands, bounds and draft adapter PASS"
