-- In-guest file editor. The document knows bytes and line ranges, not
-- consoles or files. The session owns commands; its adapters own I/O.
-- The compiled-in shell supplies those adapters, but tests and future views
-- can drive the same module without a shell or a filesystem.
local Editor = {}

local Document = {}
Document.__index = Document

-- Keep a byte string rather than one table entry per line: even a file
-- consisting entirely of newlines stays small in the bounded Luau arena.
-- The frontend uses line ranges, not this representation, so a later gap
-- buffer or rope can implement the same contract.
function Document.new(text, limit)
    local eol = #text == 0 or text:sub(-1) == "\n"
    local body = eol and text:sub(1, -2) or text
    local _, separators = body:gsub("\n", "")
    local count = #text > 0 and separators + 1 or 0
    return setmetatable({body = body, count = count, eol = eol,
        cursor = count > 0 and 1 or 0, limit = limit}, Document)
end

function Document:bytes()
    return self.body .. (self.count > 0 and self.eol and "\n" or "")
end

function Document:lineCount()
    return self.count
end

function Document:lastBlank()
    return self.count > 0 and (self.body == "" or self.body:sub(-1) == "\n")
end

function Document:lineStart(index)
    if index == self.count + 1 then return #self.body + 2 end
    local at = 1
    for _ = 2, index do at = assert(self.body:find("\n", at, true)) + 1 end
    return at
end

function Document:lineRange(first, last)
    local rows, at = {}, self:lineStart(first)
    for _ = first, last do
        local nl = self.body:find("\n", at, true)
        table.insert(rows, self.body:sub(at, nl and nl - 1 or #self.body))
        at = nl and nl + 1 or #self.body + 1
    end
    return rows
end

-- Replace an inclusive range, or insert at first when last == first-1.
-- Validate the whole proposed edit before changing the document.
function Document:splice(first, last, rows)
    local count = self.count
    assert(first >= 1 and first <= count + 1 and last >= first - 1 and last <= count)
    local nextCount = count - (last - first + 1) + #rows
    local parts = {}
    if first > 1 then table.insert(parts, self.body:sub(1, self:lineStart(first) - 2)) end
    if #rows > 0 then table.insert(parts, table.concat(rows, "\n")) end
    if last < count then table.insert(parts, self.body:sub(self:lineStart(last + 1))) end
    local body = table.concat(parts, "\n")
    -- An empty unterminated last row has no byte representation. Terminate
    -- it so a deliberately inserted blank line is still present on reopen.
    local eol = self.eol or (nextCount > 0 and (body == "" or body:sub(-1) == "\n"))
    if #body + (nextCount > 0 and eol and 1 or 0) > self.limit then return false end
    self.body, self.count, self.eol = body, nextCount, eol
    self.cursor = math.min(nextCount, math.max(1, first + #rows - 1))
    return true
end

Editor.Document = Document

-- Storage is deliberately a separate adapter. fs.stat gives nil for a
-- missing file, not for a permission or I/O error. The shell has one draft
-- and a sealed one cannot be written, so saving over a draft that this
-- editor sealed stages its files again. fs.staged lists those files (empty
-- for anyone else's draft) and fs.mark adds one; a begin or discard by
-- anyone forgets them. Any other draft is refused here, before typing.
function Editor.file(fs, path, limit, chunk, maxFiles, maxDraft)
    local function read(name)
        local generation = fs.generation()
        local info = fs.stat(name)
        if not info then
            assert(fs.generation() == generation, "file view changed")
            return nil
        end
        assert(info.kind == "file", "not a file")
        assert(info.size <= limit, "file exceeds editor limit")
        local parts = {}
        for offset = 0, info.size - 1, chunk do
            local want = math.min(chunk, info.size - offset)
            local part = fs.read(name, offset, want)
            assert(#part == want, "short file read")
            table.insert(parts, part)
        end
        assert(fs.generation() == generation, "file view changed")
        local text = table.concat(parts)
        assert(not text:find("\0", 1, true), "NUL-containing files are not text")
        return text
    end

    -- Seal one draft holding exactly these files, or leave none behind.
    local function stage(files, check)
        fs.begin() -- failure must not discard someone else's draft
        local ok, err = pcall(function()
            check()
            for _, file in ipairs(files) do
                fs.write(file.path, file.text:sub(1, chunk)) -- replace, including empty
                for offset = chunk, #file.text - 1, chunk do
                    fs.write_at(file.path, offset, file.text:sub(offset + 1, offset + chunk))
                end
            end
            fs.seal()
        end)
        if not ok then
            if not pcall(fs.discard) then
                error("save failed; draft cleanup unconfirmed: " .. tostring(err), 0)
            end
            error(err, 0)
        end
        for _, file in ipairs(files) do fs.mark(file.path) end
    end

    -- begin succeeds only when there is no draft, so nothing is lost here.
    if pcall(fs.begin) then fs.discard()
    elseif #fs.staged() == 0 then
        error("cannot start a draft: one is already open, or storage is read-only; "
            .. ":commit or fs.discard() an open draft first", 0)
    end
    local staged = fs.staged()
    local base = read(path)
    if base == nil then
        local parent = path:match("^(.+)/[^/]*$")
        local info = parent and fs.stat(parent)
        if parent and not (info and info.kind == "directory") then
            error("folder does not exist: " .. parent, 0)
        end
    end
    if #staged >= maxFiles and not table.find(staged, path) then
        error(string.format("the draft already holds %d files; :commit it first", #staged), 0)
    end

    -- The draft being replaced, and whether it is off the volume just now.
    local earlier, generation, removed = nil, nil, false
    return {
        base = base,
        save = function(text)
            assert(#text <= limit, "file exceeds editor limit")
            local function unchanged()
                assert(read(path) == base, "file changed; reopen before saving")
            end
            if #staged == 0 then stage({{path = path, text = text}}, unchanged); return end
            if not earlier then
                unchanged()
                local files = {}
                for _, name in ipairs(staged) do
                    table.insert(files, {path = name, text = assert(read(name), "draft file missing")})
                end
                generation = fs.generation()
                earlier = files
            end
            local function published()
                assert(fs.generation() == generation, "published files changed")
            end
            local files = {}
            for _, file in ipairs(earlier) do
                if file.path ~= path then table.insert(files, file) end
            end
            table.insert(files, {path = path, text = text})
            local size = 0
            for _, file in ipairs(files) do size += math.ceil(#file.text / chunk) * chunk end
            if size > maxDraft then
                error(string.format("the draft would exceed %d KiB with its other files; shorten this text, or q! and :commit the draft first", maxDraft // 1024), 0)
            end
            if not removed then fs.discard(); removed = true end
            local ok, err = pcall(stage, files, published)
            if ok then return end
            if pcall(stage, earlier, published) then
                removed = false
                error(tostring(err) .. "; the earlier draft is kept", 0)
            end
            error(tostring(err) .. "; the earlier draft could not be put back: w tries again, q! loses it", 0)
        end,
    }
end

local function range(doc, args, allowZero)
    local first, last = args:match("^(%d+)%s+(%d+)$")
    if not first then first = args:match("^(%d+)$"); last = first end
    if args == "" then first = doc.cursor; last = first end
    first, last = tonumber(first), tonumber(last)
    if not first or not last or first < (allowZero and 0 or 1) or last < first or last > doc:lineCount() then
        return nil, nil
    end
    return first, last
end

-- Never emit terminal control bytes from the file or mistake them for input.
-- This is a byte-oriented view; it does not normalize the document.
local function shown(text)
    local prefix = text:sub(1, 512)
    prefix = prefix:gsub("[^ -~]", function(c) return string.format("\\x%02X", string.byte(c)) end)
    return prefix .. (#text > 512 and " [preview truncated]" or "")
end

local function collect(io, limit)
    io.print("Enter text; . finishes, :cancel aborts; prefix a literal . or : with another.")
    local rows, size, rejected = {}, 0, false
    while true do
        local line = io.read(true)
        if line == nil then
            rejected = true
            io.print("Input refused; finish or cancel to discard this edit.")
        elseif line == ":cancel" then return nil
        elseif line == "." then return not rejected and rows or nil
        elseif not rejected then
            if line:sub(1, 2) == ".." or line:sub(1, 2) == "::" then line = line:sub(2) end
            size += #line + 1
            if size > limit + 1 then
                rejected = true
                io.print("Input exceeds editor limit; finish or cancel to discard this edit.")
            else table.insert(rows, line) end
        end
    end
end

local HELP = "p [first [last]] show numbered lines (up to 20); a [line] append after (0 = start)\n"
    .. "c [first [last]] replace; d [first [last]] delete; eol toggle final LF\n"
    .. "s status; w seal draft and return; q quit unchanged; q! abandon; ? help"

function Editor.run(io, file, limit)
    local doc = Document.new(file.base or "", limit)
    local function dirty() return doc:bytes() ~= (file.base or "") end
    local function status()
        io.print(string.format("%d lines, %d bytes, line %d, %s%s", doc:lineCount(), #doc:bytes(), doc.cursor,
            dirty() and "modified" or "unchanged", file.base == nil and " (new file)" or ""))
        io.print(doc.eol and "Final LF on" or "Final LF off")
    end
    status()
    io.print("? for editor commands")
    while true do
        local line = io.read(false)
        if line == nil then io.print("Command refused")
        else
            local cmd, args = line:match("^%s*(%S+)%s*(.-)%s*$")
            if not cmd then continue end
            if cmd == "?" and args == "" then io.print(HELP)
            elseif cmd == "s" and args == "" then status()
            elseif cmd == "q!" and args == "" then return
            elseif cmd == "q" and args == "" then
                if not dirty() then return end
                io.print("Unsaved changes; w to seal or q! to abandon")
            elseif cmd == "w" and args == "" then
                if not dirty() and file.base ~= nil then io.print("Unchanged; nothing to seal"); return end
                local ok, err = pcall(file.save, doc:bytes())
                if ok then io.print("Editor draft sealed; :run to try it, :commit to publish"); return end
                io.print("Save refused: " .. tostring(err):gsub("^editor:%d+: ", ""))
            elseif cmd == "eol" and args == "" then
                if doc.eol and doc:lastBlank() then
                    io.print("Delete the final blank line before removing its LF")
                elseif doc.eol or #doc:bytes() < limit then doc.eol = not doc.eol; status()
                else io.print("Final LF would exceed editor limit") end
            elseif cmd == "p" or cmd == "a" or cmd == "c" or cmd == "d" then
                local first, last = range(doc, args, cmd == "a")
                if not first or (cmd == "a" and first ~= last) then io.print("Invalid line range")
                elseif cmd == "p" then
                    if last - first >= 20 then io.print("Print at most 20 lines at once")
                    else
                        for i, row in ipairs(doc:lineRange(first, last)) do
                            io.print(string.format("%d  %s", first + i - 1, shown(row)))
                        end
                        doc.cursor = last
                    end
                else
                    if cmd == "a" then first += 1; last = first - 1 end
                    local rows = cmd == "d" and {} or collect(io, limit)
                    if rows and not doc:splice(first, last, rows) then io.print("Edit exceeds editor limit") end
                end
            else io.print("Unknown command; ? for help") end
        end
    end
end

return Editor
