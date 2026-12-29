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
-- Like the native one it holds one draft, which sealing freezes.
local function backend(published)
    local state = {published = published, generation = "1", discards = 0, writes = 0, marks = {}}
    local function visible(path) return (state.draft or state.published)[path] end
    local function writable() assert(state.draft and not state.sealed, "no writable draft") end
    local fs = {
        generation = function() return state.generation end,
        stat = function(path)
            if state.statError then error("denied") end
            local value = visible(path)
            if value == true then return {kind = "directory", size = 0} end
            if value ~= nil then return {kind = "file", size = #value} end
            return nil
        end,
        read = function(path, offset, n) return visible(path):sub(offset + 1, offset + n) end,
        begin = function()
            assert(not state.draft, "draft already open")
            assert(not state.failBegin, "begin refused")
            state.draft = table.clone(state.published); state.marks = {}
        end,
        write = function(path, data) writable(); state.draft[path] = data; state.writes += 1 end,
        write_at = function(path, offset, data)
            writable()
            assert(not state.failWrite, "injected write failure")
            eq(offset, #state.draft[path])
            state.draft[path] ..= data; state.writes += 1
        end,
        seal = function()
            writable()
            if state.failSeals and state.failSeals > 0 then state.failSeals -= 1; error("seal refused") end
            state.sealed = true
        end,
        discard = function()
            assert(state.draft, "no draft")
            state.draft = nil; state.sealed = nil; state.marks = {}; state.discards += 1
        end,
        staged = function() return table.clone(state.marks) end,
        mark = function(path) table.insert(state.marks, path) end,
    }
    return state, fs
end
local function open(fs, path) return Editor.file(fs, path, 64, 4, 3, 72) end
local function refused(text, f, ...)
    local ok, err = pcall(f, ...)
    assert(not ok and tostring(err):find(text, 1, true), tostring(err))
end

local state, fs = backend({source = "old"})
local file = open(fs, "source")
assert(not state.draft) -- opening leaves no draft behind
file.save("abcdefghij")
eq(state.draft.source, "abcdefghij"); eq(state.published.source, "old"); eq(state.writes, 3); assert(state.sealed)

-- Save over the editor's own draft, add files to it, up to the limit.
file = open(fs, "source"); eq(file.base, "abcdefghij")
file.save("fixed"); eq(state.draft.source, "fixed"); assert(state.sealed)
open(fs, "two").save("second"); open(fs, "three").save("")
open(fs, "source").save("again")
eq(state.draft.source, "again"); eq(state.draft.two, "second"); eq(state.draft.three, "")
eq(#state.marks, 3); eq(state.published.source, "old")
refused("already holds 3 files", open, fs, "four")
-- Sizes count in whole chunks: 8 + 64 bytes fit in 72, 12 + 64 do not. A
-- refusal happens before the earlier draft is touched.
file = open(fs, "three"); file.save("12345")
file = open(fs, "two"); state.discards = 0
refused("the draft would exceed", file.save, string.rep("x", 64))
eq(state.discards, 0); eq(state.draft.two, "second")
file.save("second"); open(fs, "three").save("")
file = open(fs, "two"); file.save(string.rep("x", 64)); open(fs, "two").save("second")

-- A save that fails puts the earlier draft back and can be retried.
file = open(fs, "two")
state.failSeals = 1
refused("the earlier draft is kept", file.save, "new")
eq(state.draft.two, "second"); eq(state.draft.source, "again"); assert(state.sealed); eq(#state.marks, 3)
state.failSeals = 2
refused("could not be put back", file.save, "new")
assert(not state.draft)
file.save("new"); eq(state.draft.two, "new"); eq(state.draft.source, "again"); eq(#state.marks, 3)
file = open(fs, "two"); state.failSeals = 2
refused("could not be put back", file.save, "x")
state.generation = "2"
refused("published files changed", file.save, "x")

-- Someone else's draft is refused on opening and never touched.
state, fs = backend({source = "old"})
fs.begin(); fs.write("source", "unrelated")
refused("cannot start a draft", open, fs, "source")
eq(state.discards, 0); eq(state.draft.source, "unrelated")
fs.discard()
file = open(fs, "source")
state.discards = 0; fs.begin()
assert(not pcall(file.save, "new")); eq(state.discards, 0)
state.draft = nil; state.published = {source = "someone else's edit"}; state.writes = 0
refused("file changed", file.save, "new"); eq(state.discards, 1); eq(state.writes, 0)
state, fs = backend({source = "old"}); state.failBegin = true
refused("cannot start a draft", open, fs, "source")

state, fs = backend({source = "old"})
file = open(fs, "source"); state.discards = 0
state.failWrite = true
assert(not pcall(file.save, "new text")); eq(state.discards, 1); eq(state.published.source, "old")
state.failWrite = false; state.failSeals = 1
assert(not pcall(file.save, "new")); eq(state.discards, 2)
state, fs = backend({dir = true, plain = "x"})
file = open(fs, "dir/source")
assert(file.base == nil); file.save(""); eq(state.draft["dir/source"], ""); assert(state.sealed)
refused("folder does not exist: none", open, fs, "none/source")
refused("folder does not exist: plain", open, fs, "plain/source")
state, fs = backend({source = "x\0y"})
refused("NUL", open, fs, "source")
state, fs = backend({source = string.rep("x", 65)})
refused("exceeds editor limit", open, fs, "source")
state.statError = true
refused("denied", open, fs, "source")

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
