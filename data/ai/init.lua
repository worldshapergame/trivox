-- The AI helper. A chat line that starts with "." goes to an AI model on the player's own computer (Ollama, setting
-- "ai server"; model "ai model", qwen3:14b by default). It works through tools: it runs commands and Lua, reads the
-- game's log, talks in the chat, waits and wakes itself on events, and keeps going until it calls finish or a player
-- types .stop. One AI per world, on the host: visitors' lines are sent to it, its words go to everyone.
--
-- Kept with the world (mods/ folder): ai-state.json (the talk it sees, its digest of older talk, its notes and wake
-- rules) and ai-history.jsonl (everything said and done, for recall, and how long each step took).

local PROMPT = game.read("prompt.md") or ""

local S = {}  -- the AI's state (a new one for each world)
local function fresh()
  S = {
    status = "idle",   -- idle, starting, thinking, acting, waiting
    doing = "",        -- what it is doing (shown on the screen)
    messages = {},     -- the talk the model sees (after the summary)
    summary = "",      -- the digest of the talk before
    notes = "",        -- its notebook
    wakes = {},        -- wake rules: {id, match, kinds, pattern, once, note}
    nextWake = 1,
    inbox = {},        -- what happened since it last looked: {text, wake}
    images = {},       -- pictures to show it with the next message
    gen = 1,           -- (a stop starts a new one: what the old work waited for is dropped)
    logSeq = nil,      -- the last line of the game log it read
    world = false,
    tokens = 0,        -- how big the last request was (tokens)
    thinkChars = 0, outChars = 0,
    effort = "quick",  -- how hard it thinks before each step (it picks: the effort tool)
    nextEffort = nil,  -- (the effort a wake rule or a wait asked for, from the next turn)
    thinkTokens = 0, thinkText = {},
    wakeAt = nil,      -- (a wake is due: soon, so lines that come together are read together)
    waitUntil = nil,
    lastCall = "", sameCalls = 0,
    help = nil,        -- what `help` says (the list of commands)
    vision = nil,      -- whether the model sees pictures (asked once)
    thinkTail = "",    -- (the end of its thinking as it comes: shown faint under the chat)
    starts = 0,        -- (times the game started Ollama for this request)
  }
end
fresh()

local function setting(k, d)
  local v = game.setting(k)
  if v == nil or v == "" then return d end
  return v
end
local function model() return setting("ai model", "qwen3:14b") end
local function ctxSize() return math.max(4096, math.floor(tonumber(setting("ai context", "24576")) or 24576)) end
-- how hard it thinks before each step: the most thinking tokens at each effort (past that, the thinking is cut and
-- it acts on what it had). The AI picks with the effort tool; ".think LEVEL" fixes one for it ("auto": it picks).
local EFFORT = {quick = 0, light = 300, normal = 1000, deep = math.huge}
-- how long the model stays on the graphics card after a step: short, so the game has the card back soon after the
-- AI rests (a 14B model takes 11-13 GB of 16; held 30 minutes, the game froze for want of memory)
local KEEP = "2m"
local function fixedEffort()
  local t = setting("ai think", "auto"):lower()
  if t == "off" then return "quick" end
  if EFFORT[t] then return t end
  return nil  -- (auto, or "on" from before there were levels)
end
local function effort() return fixedEffort() or (EFFORT[S.effort or ""] and S.effort) or "quick" end
local function myName() return setting("player name", "player") end

-- ------------------------------------------------------------------ what everyone sees
local function hasWake()
  for _, m in ipairs(S.inbox) do if m.wake then return true end end
  return false
end

local function showHere(text, kind)
  for line in (tostring(text) .. "\n"):gmatch("(.-)\n") do
    if line:match("%S") then game.show(line, kind) end
  end
end
-- a line on every screen (kind "ai": the AI's words; nil: plain)
local function showAll(text, kind, to)
  if not to or to == "" or to:lower() == myName():lower() then showHere(text, kind) end
  if game.hosting() then game.send("ai line", game.json({text = text, kind = kind or "", to = to or ""})) end
end
-- what it is doing now, faint under everyone's chat (no chat line): its state, then the end of its thinking as it
-- comes; it goes when it rests
local function setState(st, doing)
  S.status = st
  S.doing = doing or ""
  local title = st == "idle" and "" or ("AI " .. st .. (S.doing ~= "" and (": " .. S.doing) or ""))
  local text = st == "thinking" and S.thinkTail or ""
  game.chat_live(title, text)
  if game.hosting() and (title ~= S.sentTitle or text ~= S.sentText) and
      (st ~= S.sentStatus or S.clock - (S.liveAt or -1) >= 0.4) then
    S.sentTitle, S.sentText, S.sentStatus, S.liveAt = title, text, st, S.clock
    game.send("ai live", game.json({title = title, text = text:sub(-400)}))
  end
end

-- ------------------------------------------------------------------ memory
local function save()
  if not S.world or not game.hosting() then return end
  local keep = {}
  for i, m in ipairs(S.messages) do keep[i] = m end
  game.store("ai-state.json", game.json({version = 1, summary = S.summary, notes = S.notes, wakes = S.wakes,
    nextWake = S.nextWake, effort = S.effort, messages = keep}))
end
local function remember(kind, text)
  if not S.world or not game.hosting() then return end
  local t, day = game.time()
  game.store("ai-history.jsonl", game.json({day = day, t = math.floor(t * 1440), kind = kind, text = text}) .. "\n", "append")
end
local function load()
  local s = game.store("ai-state.json")
  local j = s and game.unjson(s)
  if type(j) ~= "table" then return end
  S.summary = j.summary or ""
  S.notes = j.notes or ""
  S.wakes = j.wakes or {}
  S.nextWake = j.nextWake or (#S.wakes + 1)
  if EFFORT[j.effort or ""] then S.effort = j.effort end
  S.messages = j.messages or {}
  -- a tool call cut off when the game closed gets its answer, so the talk reads right
  local last = S.messages[#S.messages]
  if last and last.role == "assistant" and last.tool_calls then
    for _, c in ipairs(last.tool_calls) do
      local f = c["function"] or {}
      S.messages[#S.messages + 1] = {role = "tool", tool_name = f.name or "?", content = "(not finished: the game closed)"}
    end
  end
end
local function push(m)
  S.messages[#S.messages + 1] = m
  if m.role == "assistant" then
    local calls = {}
    for _, c in ipairs(m.tool_calls or {}) do
      local f = c["function"] or {}
      calls[#calls + 1] = (f.name or "?") .. " " .. game.json(f.arguments or {})
    end
    remember("ai", (m.content or "") .. (#calls > 0 and ("\n[tools] " .. table.concat(calls, "\n")) or ""))
  elseif m.role == "tool" then
    remember("result " .. (m.tool_name or ""), m.content)
  else
    remember(m.role, m.content)
  end
end

-- ------------------------------------------------------------------ the request to the model
local TOOLS, BY_NAME = {}, {}
local function tool(name, desc, props, required, run)
  local params = {type = "object", properties = props}
  if required and #required > 0 then params.required = required end
  TOOLS[#TOOLS + 1] = {type = "function", ["function"] = {name = name, description = desc, parameters = params}}
  BY_NAME[name] = {run = run, def = TOOLS[#TOOLS]}
end
local function str(d) return {type = "string", description = d} end
local function num(d) return {type = "number", description = d} end
local function bool(d) return {type = "boolean", description = d} end

local function clock()
  local t, day = game.time()
  local m = math.floor(t * 1440 + 0.5) % 1440
  return string.format("day %d, %02d:%02d", day, m // 60, m % 60)
end
local function where()
  local p = game.player()
  if not p.block then return "" end  -- (in blocks, as commands count; p.x, p.y, p.z are metres)
  local s = string.format("%s stands at %d %d %d", myName(), p.block.x, p.block.y, p.block.z)
  if p.yaw then  -- which way they face (yaw 0: north, -z; 90 degrees: east, +x)
    local fx, fz = math.sin(p.yaw), -math.cos(p.yaw)
    local ns = fz < -0.38 and "north" or fz > 0.38 and "south" or ""
    local ew = fx > 0.38 and "east" or fx < -0.38 and "west" or ""
    s = s .. ", faces " .. ns .. ew
    if (p.pitch or 0) < -0.5 then s = s .. " and down" elseif (p.pitch or 0) > 0.5 then s = s .. " and up" end
  end
  if p.there then
    s = s .. string.format(", looks at the block at %d %d %d (there)", p.there.x, p.there.y, p.there.z)
  else
    s = s .. ", looks at the sky"
  end
  return s
end

local function systemText()
  local s = PROMPT
  local grammar = game.docs("How a line is read")
  if grammar then s = s .. "\n\n# The command language (from the game's own lessons)\n" .. grammar end
  if S.help then s = s .. "\n\n# Every command (`help <command>` and the docs tool tell more)\n" .. S.help end
  s = s .. "\n\nThe host player (`me` in commands) is " .. myName() .. "."
  if S.notes ~= "" then s = s .. "\n\n# Your notes (the notes tool changes them)\n" .. S.notes end
  if #S.wakes > 0 then
    s = s .. "\n\n# Your wake rules\n"
    for _, w in ipairs(S.wakes) do
      s = s .. string.format("%d: %s%s%s%s%s\n", w.id, w.match, w.kinds ~= "" and (" (kinds: " .. w.kinds .. ")") or "",
        w.once and " once" or "", w.effort and (" effort " .. w.effort) or "", w.note ~= "" and (" - " .. w.note) or "")
    end
  end
  if S.summary ~= "" then s = s .. "\n\n# What happened before (a digest of older talk: requests, the lines you ran and what they changed; " ..
    "recall finds the exact words)\n" .. S.summary end
  return s
end

local function chars()
  local n = #systemText()
  for _, m in ipairs(S.messages) do n = n + #(m.content or "") + (m.tool_calls and #game.json(m.tool_calls) or 0) + 12 end
  return n
end

local send, startTurn, runTools

-- nobody answers at the AI server: when it is this computer's, the game starts Ollama (twice at most for one
-- request) and `again` runs as soon as it answers. false: it could not (S.startWhy says why)
local function startServer(gen, again)
  if S.starts >= 2 then return false end
  local ok, why = game.ai.start()
  if not ok then S.startWhy = why return false end
  S.starts, S.startWhy = S.starts + 1, nil
  setState("starting", "Ollama on this computer")
  local tries = 0
  local function poll()
    if gen ~= S.gen then return end
    tries = tries + 1
    S.req = game.ai.request{path = "/api/version", timeout = 2, on_done = function(res)
      if gen ~= S.gen then return end
      S.req = nil
      if res.ok then return again() end
      if tries >= 60 then
        setState("idle")
        return showAll("[AI] Ollama was started but does not answer at " .. game.ai.server() .. " after a minute. " ..
          "Type your line again, or start Ollama yourself.", "error")
      end
      game.after(1, poll)
    end}
  end
  poll()
  return true
end

local function failed(why)
  S.req = nil
  setState("idle")
  showAll("[AI] " .. why, "error")
  game.note("ai error", why)
end

-- older talk leaves the model's memory as a digest the game writes at once (no model call: a written summary kept
-- everyone waiting a minute or more): each request, the lines it ran with what they changed, what it said, how it
-- ended. The digest keeps its newest part when it grows; recall still finds every word.
local DIGEST_MAX = 6000
local function digestOf(msgs, last)
  local out = {}
  local function add(s) out[#out + 1] = s end
  local function short(s, n)
    s = tostring(s or ""):gsub("%s+", " ")
    return #s > n and (s:sub(1, n) .. "...") or s
  end
  for i = 1, last do
    local m = msgs[i]
    if m.role == "user" then
      local n = 0
      for line in (m.content or ""):gmatch("[^\n]+") do
        if not line:match("^%(") and n < 6 then add("- " .. short(line, 300)) n = n + 1 end
      end
    elseif m.role == "assistant" then
      for _, tc in ipairs(m.tool_calls or {}) do
        local f = tc["function"] or {}
        local a = type(f.arguments) == "table" and f.arguments or {}
        if f.name == "run" then add("  ran: " .. short(a.commands or a.command or a.line, 300))
        elseif f.name == "lua" then add("  lua: " .. short(a.code, 160))
        elseif f.name == "say" then add("  said: " .. short(a.text, 200))
        elseif f.name == "finish" and a.summary then add("  done: " .. short(a.summary, 200))
        end
      end
    elseif m.role == "tool" and m.tool_name == "run" then
      local c = m.content or ""
      if c:find("COULD NOT READ") or c:find("FAILED") then add("    (failed)")
      else
        local changed = c:match("%(done: ([^)]*)%)")
        if changed then add("    (" .. changed .. ")") end
      end
    end
  end
  return table.concat(out, "\n")
end

local function summarise(after)
  local msgs = S.messages
  local keepFrom = #msgs + 1
  local budget, kept = ctxSize() * 3.5 * 0.25, 0
  while keepFrom > 1 do
    local m = msgs[keepFrom - 1]
    kept = kept + #(m.content or "") + (m.tool_calls and #game.json(m.tool_calls) or 0)
    if kept > budget then break end
    keepFrom = keepFrom - 1
  end
  while keepFrom <= #msgs and msgs[keepFrom].role == "tool" do keepFrom = keepFrom + 1 end  -- (with their call)
  if keepFrom <= 2 then keepFrom = math.min(#msgs, 3) end
  while keepFrom > 1 and msgs[keepFrom] and msgs[keepFrom].role == "tool" do keepFrom = keepFrom - 1 end
  if keepFrom <= 1 then return after() end
  local d = digestOf(msgs, keepFrom - 1)
  local all = (S.summary ~= "" and (S.summary .. "\n") or "") .. d
  if #all > DIGEST_MAX then  -- (the oldest lines go; recall has them)
    local cut = all:find("\n", #all - DIGEST_MAX + 1, true)
    all = "(older: ask recall)\n" .. all:sub((cut or (#all - DIGEST_MAX)) + 1)
  end
  S.summary = all
  local rest = {}
  for i = keepFrom, #msgs do rest[#rest + 1] = msgs[i] end
  S.messages = rest
  S.tokens = 0
  remember("summary", d)
  save()
  after()
end

local function flushInbox()
  if #S.inbox == 0 and #S.images == 0 then return end
  local lines = {}
  local from = math.max(1, #S.inbox - 59)
  if from > 1 then lines[1] = "(" .. (from - 1) .. " older lines left out; the log tool has them)" end
  for i = from, #S.inbox do lines[#lines + 1] = S.inbox[i].text end
  lines[#lines + 1] = "(now: " .. clock() .. "; " .. where() .. ")"
  local m = {role = "user", content = table.concat(lines, "\n")}
  if #S.images > 0 then m.images = S.images end
  S.inbox, S.images = {}, {}
  push(m)
end

-- its thinking ran past what its effort allows: the request ends there, and the next one (no thinking) has what it
-- thought so far, so it acts on it
local function cutThinking()
  local gen, lvl = S.gen, effort()
  S.thinkTail = ""
  local thought = table.concat(S.thinkText)
  if #thought > 2500 then thought = "..." .. thought:sub(-2500) end
  if S.req then game.ai.cancel(S.req) S.req = nil end
  S.reqToken = nil  -- (anything still coming from it is dropped)
  S.cutNote = "(the game: your thinking reached the limit of effort " .. lvl .. " (about " .. EFFORT[lvl] ..
    " tokens) and was cut. What you had thought so far:\n" .. thought .. "\nNow act on it: call tools. If this " ..
    "needs more thought, raise your effort with the effort tool.)"
  remember("cut", "thinking cut at effort " .. lvl .. " (" .. S.thinkTokens .. " tokens)")
  game.after(0, function() if gen == S.gen and not S.req then send() end end)
end

local function onLine(line)
  local j = game.unjson(line)
  if type(j) ~= "table" then return end
  if j.error then S.streamError = tostring(j.error) return end
  local m = j.message
  if m then
    if m.thinking and m.thinking ~= "" then
      S.thinkChars = S.thinkChars + #m.thinking
      S.thinkTokens = S.thinkTokens + 1  -- (a streamed piece is a token)
      S.thinkText[#S.thinkText + 1] = m.thinking
      S.thinkTail = S.thinkTail .. m.thinking
      if #S.thinkTail > 900 then S.thinkTail = S.thinkTail:sub(-600) end
      local lvl = effort()
      setState("thinking", string.format("%d words so far (%s)", math.floor(S.thinkChars / 5.5), lvl))
      -- (only thinking it was asked for: a model that thinks anyway is not cut again and again)
      if S.reqThinks and S.thinkTokens > EFFORT[lvl] then return cutThinking() end
    end
    if (m.content and m.content ~= "") or m.tool_calls then S.thinkTail = "" end  -- (its thinking is over)
    if m.content and m.content ~= "" then
      S.content = S.content .. m.content
      S.outChars = S.outChars + #m.content
      setState("thinking", "writing")
    end
    for _, c in ipairs(m.tool_calls or {}) do S.calls[#S.calls + 1] = c end
  end
  if j.done then
    S.tokens = (j.prompt_eval_count or 0) + (j.eval_count or 0)
    -- (where a step's time goes: loading the model, reading the talk, writing)
    local function s(ns) return (tonumber(ns) or 0) / 1e9 end
    remember("speed", string.format("%s: load %.1f s, read %d tokens in %.1f s, wrote %d in %.1f s, %.1f s in all",
      effort(), s(j.load_duration), j.prompt_eval_count or 0, s(j.prompt_eval_duration), j.eval_count or 0,
      s(j.eval_duration), s(j.total_duration)))
  end
end

local function onDone(res, gen)
  if gen ~= S.gen then return end
  S.req = nil
  S.thinkTail = ""
  if S.streamError or not res.ok then
    local body = res.body or ""
    local why = S.streamError or res.error or ("the server answered " .. tostring(res.status))
    if not S.noThink and (why:find("think") or body:find("think")) then
      S.noThink = true
      return send()
    end
    if why:find("not found") or body:find("not found") or res.status == 404 then
      return failed("The model " .. model() .. " is not on the AI server. On that computer run: ollama pull " .. model() ..
        " (or pick another with .model NAME)")
    end
    if (res.status or 0) == 0 then
      if startServer(gen, send) then return end
      return failed("No AI server answers at " .. game.ai.server() .. ". Install Ollama (ollama.com) and start it, " ..
        "then type your line again (another computer: .server http://ADDRESS:11434). " .. why ..
        (S.startWhy and (" (" .. S.startWhy .. ")") or ""))
    end
    return failed("the AI server: " .. why .. (body ~= "" and (" " .. body:sub(1, 300)) or ""))
  end
  S.starts = 0
  local content = (S.content or ""):gsub("<think>.-</think>", ""):gsub("^%s+", ""):gsub("%s+$", "")
  local msg = {role = "assistant", content = content}
  if #S.calls > 0 then msg.tool_calls = S.calls end
  push(msg)
  if content ~= "" and content ~= S.lastSaid then  -- (what it said with `say` just before is not said twice)
    S.lastSaid = content
    showAll("[AI] " .. content, "ai")
    game.note("ai said", content)
  end
  if #S.calls == 0 and not S.nudged then
    -- words alone change nothing ("one moment..." builds nothing): once, it is told so, and goes on with tools or
    -- ends with finish
    S.nudged = true
    push({role = "user", content = "(the game: you called no tool, so nothing happened in the world. If there is " ..
      "work to do, call the tools for it now. If you only answered, or the job is done, call finish.)"})
    return send()
  end
  if #S.calls > 0 then S.nudged = false end
  if #S.calls == 0 then  -- it ends its turn when it calls no tool (the second time in a row)
    game.note("ai", "finished")
    S.effort, S.fails = "quick", 0
    setState("idle")
    save()
    if hasWake() then game.after(0, startTurn) end
    return
  end
  runTools(S.calls, 1, gen)
end

send = function()
  local gen = S.gen
  S.content, S.calls, S.streamError = "", {}, nil
  S.thinkChars, S.outChars, S.thinkTokens, S.thinkText, S.thinkTail = 0, 0, 0, {}, ""
  local tools = {}
  for _, t in ipairs(TOOLS) do
    if t["function"].name ~= "view_picture" or S.vision then tools[#tools + 1] = t end
  end
  local msgs = {{role = "system", content = systemText()}}
  for _, m in ipairs(S.messages) do msgs[#msgs + 1] = m end
  if S.cutNote then msgs[#msgs + 1] = {role = "user", content = S.cutNote} end
  local lvl = effort()
  local body = {model = model(), messages = msgs, tools = tools, stream = true, keep_alive = KEEP,
    options = {num_ctx = ctxSize()}}
  if not S.noThink then body.think = lvl ~= "quick" and not S.cutNote end  -- (false: it answers at once)
  S.reqThinks = body.think == true
  S.cutNote = nil
  setState("thinking", "reading (" .. lvl .. ")")
  local token = {}
  S.reqToken = token
  S.req = game.ai.request{path = "/api/chat", body = body, timeout = lvl == "deep" and 86400 or 7200,
    on_line = function(l) if S.reqToken == token then onLine(l) end end,
    on_done = function(res) if S.reqToken == token then onDone(res, gen) end end}
end

startTurn = function()
  if not S.world or S.req or S.toolsRunning or S.status == "starting" then return end
  local e = S.nextEffort or (S.status == "waiting" and S.waitEffort) or nil
  if e then S.effort = e end
  S.nextEffort, S.waitEffort = nil, nil
  S.waitUntil, S.wakeAt = nil, nil
  flushInbox()
  local last = S.messages[#S.messages]
  if not last or last.role == "assistant" then setState("idle") return end
  if S.vision == nil then  -- whether the model sees pictures (asked once)
    S.vision = false
    local gen = S.gen
    S.req = game.ai.request{path = "/api/show", body = {model = model()}, timeout = 30, on_done = function(res)
      if gen ~= S.gen then return end
      S.req = nil
      if (res.status or 0) == 0 then  -- (nobody answers: Ollama is started, then it asks again)
        S.vision = nil
        if startServer(gen, startTurn) then return end
        S.vision = false
      end
      for _, c in ipairs(res.json and res.json.capabilities or {}) do
        if c == "vision" then S.vision = true end
      end
      startTurn()
    end}
    return
  end
  -- (once per turn, then the request: when its fixed text alone fills the memory, checking again after the digest
  -- made digests forever)
  if math.max(S.tokens, chars() / 3.5) > ctxSize() * 0.6 then return summarise(send) end
  send()
end

local MAX_RESULT = 7000
local function cap(s)
  s = tostring(s or "")
  if #s <= MAX_RESULT then return s end
  return s:sub(1, MAX_RESULT) .. "\n... (" .. (#s - MAX_RESULT) .. " more characters cut: ask for less at a time)"
end

runTools = function(calls, i, gen)
  if gen ~= S.gen then return end
  if i > #calls then
    S.toolsRunning = false
    if S.finishing then
      S.finishing = false
      S.effort, S.fails = "quick", 0  -- (the next request starts quick again)
      setState("idle")
      save()
      if hasWake() then game.after(0, startTurn) end
      return
    end
    save()
    if S.waitUntil and not hasWake() then
      setState("waiting", S.waitWhy or "")
      return
    end
    S.waitUntil = nil
    return game.after(0, startTurn)
  end
  S.toolsRunning = true
  local f = calls[i]["function"] or {}
  local name, args = f.name or "?", f.arguments or {}
  if type(args) == "string" then args = game.unjson(args) or {command = args} end
  local key = name .. game.json(args)
  if key == S.lastCall then S.sameCalls = S.sameCalls + 1 else S.lastCall, S.sameCalls = key, 1 end
  local answered = false
  local function done(result)
    if answered or gen ~= S.gen then return end
    answered = true
    result = cap(result)
    if S.sameCalls >= 4 then
      result = result .. "\n(You have made exactly this call " .. S.sameCalls .. " times in a row. Try another way.)"
    end
    -- failures in a row raise its effort (unless the player fixed one): it thinks before it tries again
    if name == "run" or name == "lua" then
      local bad = result:find("^COULD NOT READ") or result:find("^FAILED") or result:find("\nFAILED:") or result:find("^ERROR:")
      S.fails = bad and (S.fails or 0) + 1 or 0
      local want = S.fails >= 4 and "normal" or S.fails >= 2 and "light" or nil
      if want and not fixedEffort() and EFFORT[want] > EFFORT[effort()] then
        S.effort = want
        result = result .. "\n(" .. S.fails .. " failures in a row: your effort is now " .. want ..
          ", so you think before the next step. Read the error, then `help <command>` or the docs tool.)"
      end
    end
    push({role = "tool", tool_name = name, content = result})
    runTools(calls, i + 1, gen)
  end
  local t = BY_NAME[name]
  if not t then
    local names = {}
    for _, d in ipairs(TOOLS) do names[#names + 1] = d["function"].name end
    return done("there is no tool " .. name .. "; the tools are " .. table.concat(names, ", "))
  end
  local short = game.json(args)
  if #short > 70 then short = short:sub(1, 67) .. "..." end
  setState("acting", name .. " " .. short)
  local ok, err = pcall(t.run, args, done)
  if not ok then done("the tool failed: " .. tostring(err)) end
end

-- ------------------------------------------------------------------ tools
local function text(a, ...)
  for _, k in ipairs({...}) do
    if type(a[k]) == "string" and a[k] ~= "" then return a[k] end
  end
  return nil
end

-- the docs' entry for the command a line that could not be read starts with (at the letter it failed at), so the
-- next try has the command's form and examples in front of it
local function usageOf(line, column)
  local seg = line:sub(1, column or #line)
  local from = seg:match(".*[;\n]()") or 1
  local w1, w2 = line:sub(from):lower():match("^%s*([%a_]+)%s*([%a_]*)")
  local names = {}
  if w1 and w2 and w2 ~= "" then names[#names + 1] = w1 .. " " .. w2 end
  if w1 then names[#names + 1] = w1 end
  for _, name in ipairs(names) do
    local d = game.docs(name)
    if d and d:sub(1, #name + 5):lower() == "### " .. name .. "\n" then
      if #d > 1400 then d = d:sub(1, 1400) .. "\n..." end
      return "\nHow " .. name .. " goes (from the docs):\n" .. d
    end
  end
  return ""
end

tool("run", "Runs a line of Trivox commands as the host player (several commands: separate them with ; or new " ..
  "lines). Returns everything the commands said, how many blocks changed, and the error if something failed: read " ..
  "it, fix the line and run it again.",
  {commands = str("the commands, exactly as typed in the chat but without the leading /")}, {"commands"},
  function(a, done)
    local line = text(a, "commands", "command", "line", "text")
    if not line then return done("give the commands to run: {\"commands\": \"fill ...\"}") end
    line = line:gsub("^%s*/", "")
    S.acted = true
    -- the cells the host's body is in (6 blocks tall): what was empty there before
    local p = game.player()
    local body = {}
    if p.block then
      for dy = 0, 5 do
        local x, y, z = p.block.x, p.block.y + dy, p.block.z
        if game.get(x, y, z) == 0 then body[#body + 1] = {x, y, z} end
      end
    end
    local finished = false
    local job
    job = game.run(line, {quiet = true, undo = "AI request " .. (S.job or 0), on_done = function(j)
      S.task = nil
      local out = table.concat(j.output or {}, "\n")
      local r = (out ~= "" and (out .. "\n") or "") .. "(done: " .. (j.blocks or 0) .. " blocks changed)"
      if j.error and j.error ~= "" then r = (out ~= "" and (out .. "\n") or "") .. "FAILED: " .. j.error end
      for _, c in ipairs(body) do  -- (blocks where the host stands: almost never what was meant)
        if game.get(c[1], c[2], c[3]) ~= 0 then
          r = r .. "\n(WARNING: you built where " .. myName() .. " stands, at " .. p.block.x .. " " .. p.block.y .. " " ..
            p.block.z .. ": they are inside it now. \"In front of\" means toward where they look" ..
            (p.there and (", " .. p.there.x .. " " .. p.there.y .. " " .. p.there.z .. " (there)") or "") ..
            ". If that was not asked for, clear it and build it there.)"
          break
        end
      end
      if finished then  -- it ran on after the AI was told it was still going
        S.inbox[#S.inbox + 1] = {text = "(the commands `" .. line:sub(1, 80) .. "` have finished)\n" .. r, wake = true}
        if S.status == "idle" or S.status == "waiting" then S.wakeAt = S.wakeAt or 0 end
        return
      end
      finished = true
      done(r)
    end})
    if not job.ok then
      finished = true
      local col = job.column and (" (at letter " .. job.column .. ": `" .. line:sub(job.column, job.column + 20) .. "`)") or ""
      return done("COULD NOT READ the line" .. col .. ": " .. (job.error or "?") ..
        "\nFix it and run it again (`help <command>` shows how a command goes)." .. usageOf(line, job.column))
    end
    S.task = job.task
    game.after(120, function()
      if finished then return end
      finished = true
      done("still running after 2 minutes" .. (job.task and (" as task " .. job.task) or "") ..
        "; it goes on by itself (`tasks` lists it, `stop task N` ends it). You will hear when it has finished.")
    end)
  end)

tool("lua", "Runs Lua inside the game with the full mod API (game.get, game.set, game.state, game.layers, game.run, " ..
  "game.on, game.command, game.after, game.events, game.player, game.time...). print() and the value of an " ..
  "expression come back. What it defines stays for the rest of the session.",
  {code = str("Lua code")}, {"code"},
  function(a, done)
    local code = text(a, "code", "lua", "text")
    if not code then return done("give the code: {\"code\": \"return game.get(0, 40, 0)\"}") end
    S.acted = true
    local ok, out = game.lua(code)
    done((ok and "" or "ERROR: ") .. (out ~= "" and out or (ok and "(ok, nothing printed)" or "?")))
  end)

tool("say", "Says something in the chat, to everyone or to one player. Use it to report, ask or tell players what " ..
  "you are doing.", {text = str("what to say"), to = str("a player's name (leave out: everyone)")}, {"text"},
  function(a, done)
    local t = text(a, "text", "message")
    if not t then return done("say what? {\"text\": \"...\"}") end
    local to = text(a, "to")
    if to and (to:lower() == "everyone" or to:lower() == "all" or to:lower() == "everybody") then to = nil end
    if t == S.lastSaid then return done("you have just said exactly that: go on with the work, or call finish") end
    S.lastSaid = t
    showAll("[AI] " .. t, "ai", to)
    game.note("ai said", (to and ("to " .. to .. ": ") or "") .. t)
    -- (no word of finish here: a small model read it as "finish now" and stopped after promising a castle)
    done("said. If the job is not done yet, go on with it now with run.")
  end)

tool("wait", "Pauses your work: you wake when the time is over, when a player talks to you, or when one of your " ..
  "wake rules matches (set them with wake_on first). Use it to wait for something to happen.",
  {seconds = num("how long at most (leave out: until a wake rule or a player wakes you)"),
   why = str("what you are waiting for"),
   effort = str("how hard to think when you wake: quick, light, normal or deep (leave out: as now)")}, nil,
  function(a, done)
    local s = tonumber(a.seconds)
    local e = (text(a, "effort") or ""):lower()
    S.waitEffort = EFFORT[e] and e or nil
    S.waitUntil = s and (S.clock + math.max(1, s)) or math.huge
    S.waitWhy = text(a, "why") or (s and (s .. " s") or "an event")
    done("waiting")
  end)

tool("effort", "Sets how hard you think before each of your next steps. quick: no thinking, the fastest (one clear " ..
  "step: a sphere, a fill, a short answer, reacting to an event at once). light: a short think. normal: think it " ..
  "through. deep: no limit (planning a big build, a hard problem, something that failed twice). A new request starts " ..
  "at quick: when it needs a plan, call this first. Lower it again for routine steps. Thinking that runs past the " ..
  "level's limit is cut and you act on what you had.",
  {level = str("quick, light, normal or deep"), why = str("why, in a few words")}, {"level"},
  function(a, done)
    local l = (text(a, "level", "effort") or ""):lower()
    if not EFFORT[l] then return done("the levels are quick, light, normal and deep") end
    local fixed = fixedEffort()
    if fixed then return done("the player has fixed your effort at " .. fixed .. " (.think); it stays " .. fixed) end
    S.effort = l
    done("effort " .. l .. " from your next step")
  end)

tool("finish", "Ends your work for now: you rest until a player talks to you or a wake rule matches. Call it when " ..
  "the job is done.", {summary = str("what you did (for your memory)")}, nil,
  function(a, done)
    -- a promise is not a build: finishing with no command run since the request is sent back once
    if not S.acted and not S.finishWarned and S.lastAsk then
      S.finishWarned = true
      return done("(not finished: you ran no command since " .. S.lastAsk .. ", so nothing in the world changed. " ..
        "If it asks for something to be built, changed or found out, do it now with run. If it was only talk, " ..
        "call finish again.)")
    end
    S.finishing = true
    local sum = text(a, "summary")
    game.note("ai", "finished" .. (sum and (": " .. sum) or ""))
    done("finished")
  end)

tool("wake_on", "Wakes you whenever a line of the game log matches (now and in later sessions, until you remove " ..
  "it). Log kinds: chat, command, command said, command error, break, place, join, quit, zone, behaviour, " ..
  "behaviour error, picture, ai wake, info, error. Example: {\"match\": \"went into zone castle\", \"kinds\": \"zone\"}.",
  {match = str("words the line must contain (any line: leave empty)"),
   kinds = str("kinds of line, separated by commas (leave out: any kind but the commands' own lines)"),
   lua_pattern = bool("match is a Lua pattern instead of plain words"),
   once = bool("remove the rule after it wakes you once"),
   note = str("why you set it (shown back to you when it wakes you)"),
   effort = str("how hard to think when it wakes you: quick (react at once, the default), light, normal or deep")}, nil,
  function(a, done)
    local e = (text(a, "effort") or ""):lower()
    local w = {id = S.nextWake, match = (text(a, "match", "words", "text") or ""):lower(), kinds = (text(a, "kinds", "kind") or ""):lower(),
      pattern = a.lua_pattern == true, once = a.once == true, note = text(a, "note") or "", effort = EFFORT[e] and e or nil}
    if w.pattern and not pcall(string.find, "", w.match) then return done("that is not a Lua pattern") end
    S.nextWake = S.nextWake + 1
    S.wakes[#S.wakes + 1] = w
    save()
    done("wake rule " .. w.id .. " set")
  end)

tool("wake_off", "Removes a wake rule (its number), or all of them.", {id = str("the rule's number, or all")}, {"id"},
  function(a, done)
    local id = tostring(a.id or "")
    local kept, gone = {}, 0
    for _, w in ipairs(S.wakes) do
      if id == "all" or tostring(w.id) == id then gone = gone + 1 else kept[#kept + 1] = w end
    end
    S.wakes = kept
    save()
    done(gone > 0 and ("removed " .. gone) or ("there is no wake rule " .. id))
  end)

local NOISE = {["command"] = true, ["command said"] = true, ["command error"] = true, ["command warning"] = true,
  ["ai said"] = true, ["ai asked"] = true, ["ai error"] = true, ["info"] = true}

tool("log", "Reads the game's log: every chat line, command and what it said, block placed or broken, player " ..
  "joining or leaving, zone entered, behaviour run or failed, picture taken, error. Newest last.",
  {kinds = str("only these kinds, separated by commas"), match = str("only lines with these words"),
   since = num("only lines after this number"), last = num("how many lines at most (50)")}, nil,
  function(a, done)
    local evs, lastSeq = game.events(tonumber(a.since) or 0, 20000)
    local kinds = {}
    for k in (text(a, "kinds", "kind") or ""):lower():gmatch("[^,]+") do kinds[k:match("^%s*(.-)%s*$")] = true end
    local m = (text(a, "match") or ""):lower()
    local got = {}
    for _, e in ipairs(evs) do
      if (next(kinds) == nil or kinds[e.kind]) and (m == "" or e.text:lower():find(m, 1, true)) then got[#got + 1] = e end
    end
    local n = math.max(1, math.min(500, tonumber(a.last) or 50))
    local out = {}
    for i = math.max(1, #got - n + 1), #got do
      local e = got[i]
      out[#out + 1] = string.format("#%d %.0fs %s: %s", e.seq, e.t, e.kind, e.text)
    end
    done((#out == 0 and "(no such lines)" or table.concat(out, "\n")) .. "\n(the log's last line is #" .. lastSeq .. ")")
  end)

tool("recall", "Searches everything ever said and done with you in this world (older than what you remember) for " ..
  "words.", {words = str("the words to look for")}, {"words"},
  function(a, done)
    local all = game.store("ai-history.jsonl") or ""
    local words = {}
    for w in (text(a, "words", "text", "match") or ""):lower():gmatch("%S+") do words[#words + 1] = w end
    local hits = {}
    for line in all:gmatch("[^\n]+") do
      local low = line:lower()
      local ok = #words > 0
      for _, w in ipairs(words) do ok = ok and low:find(w, 1, true) ~= nil end
      if ok then
        local j = game.unjson(line)
        if type(j) == "table" and j.kind ~= "speed" then  -- (its own timings are no memory)
          local t = tostring(j.text or "")
          if #t > 600 then t = t:sub(1, 600) .. " ..." end
          hits[#hits + 1] = string.format("[day %s %02d:%02d %s] %s", tostring(j.day), (j.t or 0) // 60, (j.t or 0) % 60, tostring(j.kind), t)
        end
      end
    end
    local from = math.max(1, #hits - 24)
    local out = {}
    for i = from, #hits do out[#out + 1] = hits[i] end
    done(#hits == 0 and "nothing found" or ((from > 1 and ("(" .. (from - 1) .. " older matches left out)\n") or "") .. table.concat(out, "\n")))
  end)

tool("notes", "Your notebook, always in your memory: plans, names of places, promises, what players like.",
  {text = str("the new notes"), mode = str("replace (default) or add")}, {"text"},
  function(a, done)
    local t = text(a, "text") or ""
    if (a.mode or "") == "add" and S.notes ~= "" then S.notes = S.notes .. "\n" .. t else S.notes = t end
    if #S.notes > 6000 then S.notes = S.notes:sub(-6000) end
    save()
    done("notes kept (" .. #S.notes .. " letters)")
  end)

tool("docs", "Reads the game's own command docs: a lesson (Places and areas, Shapes, Variables and logic, Command " ..
  "blocks...), a command (fill, sphere, whenever...), or the lists of Textures, Models, Mixes and Colours. Without a " ..
  "topic: the titles.", {topic = str("a title or a command")}, nil,
  function(a, done)
    local t = text(a, "topic", "command", "title")
    local d = t and game.docs(t)
    done(d or ((t and ("no docs called " .. t .. ". ") or "") .. "The titles:" .. game.docs()))
  end)

tool("view_picture", "Shows you a picture taken with the picture command (by its name: picture 1, castle...).",
  {name = str("the picture's name")}, {"name"},
  function(a, done)
    local name = text(a, "name") or "last"
    local png = game.picture(name)
    if not png then return done("there is no picture " .. name .. " (take one with the picture command)") end
    S.images[#S.images + 1] = game.base64(png)
    S.inbox[#S.inbox + 1] = {text = "(the picture " .. name .. ")"}
    done("you see it with the next message")
  end)

-- ------------------------------------------------------------------ talking to it
local function stopAll(who)
  local was = S.status
  S.gen = S.gen + 1
  if S.req then game.ai.cancel(S.req) S.req = nil end
  if S.task then game.run("stop task " .. S.task, {quiet = true}) S.task = nil end
  -- calls it made that never ran get an answer, so the talk reads right
  local last = S.messages[#S.messages]
  local answered = {}
  for i = #S.messages, 1, -1 do
    local m = S.messages[i]
    if m.role == "assistant" then
      if m.tool_calls then
        local have = #S.messages - i
        for k = have + 1, #m.tool_calls do
          local f = m.tool_calls[k]["function"] or {}
          answered[#answered + 1] = {role = "tool", tool_name = f.name or "?", content = "(not done: stopped)"}
        end
      end
      break
    end
  end
  for _, m in ipairs(answered) do push(m) end
  S.toolsRunning, S.finishing, S.waitUntil, S.wakeAt = false, false, nil, nil
  S.reqToken, S.cutNote, S.effort, S.nextEffort, S.waitEffort, S.fails = nil, nil, "quick", nil, nil, 0
  S.inbox[#S.inbox + 1] = {text = who .. " typed .stop: you stopped there. Do not go on with that work unless asked."}
  flushInbox()
  setState("idle")
  save()
  showAll("[AI] stopped" .. (was == "idle" and " (it was resting)" or ""), "ai")
  game.note("ai", who .. " stopped the AI")
end

local USAGE = "Start a chat line with . to talk to the AI: .build a small stone tower here. Also: .stop (stops it), " ..
  ".status, .forget (it forgets this world's talk, notes and wake rules), .model NAME, .server ADDRESS, .context " ..
  "TOKENS, .think auto|quick|light|normal|deep (auto: it picks how hard to think)"

local function ask(who, line)
  line = line:gsub("^%s+", ""):gsub("%s+$", "")
  local low = line:lower()
  local host = who == myName()
  if low == "stop" or low == "stop!" or low == "halt" then return stopAll(who) end
  if low == "help" or low == "" then return showAll(USAGE, "info", who) end
  if low == "status" then
    return showAll(string.format("[AI] %s%s; effort %s%s; model %s at %s; memory %d of %d tokens; %d wake rules",
      S.status, S.doing ~= "" and (" (" .. S.doing .. ")") or "", effort(), fixedEffort() and " (fixed)" or "",
      model(), game.ai.server(), math.floor(math.max(S.tokens, chars() / 3.5)), ctxSize(), #S.wakes), "info", who)
  end
  local key, val = low:match("^(%a+)%s+(%S+)$")
  if host and key and (key == "model" or key == "server" or key == "context" or key == "think") then
    local v = line:match("^%a+%s+(%S+)$")
    if key == "think" then
      v = v:lower()
      if v ~= "auto" and v ~= "on" and v ~= "off" and not EFFORT[v] then
        return showAll("[AI] .think auto (it picks how hard to think), quick, light, normal or deep", "info", who)
      end
    end
    game.setting("ai " .. key, v)
    if key == "model" then S.vision = nil end
    return showAll("[AI] " .. key .. " is now " .. v, "info", who)
  end
  if low == "forget" and host then
    stopAll(who)
    local keep = S.world
    fresh()
    S.world = keep
    local _, last = game.events(0, 1)
    S.logSeq = last
    save()
    return showAll("[AI] it forgot this world's talk, notes and wake rules (ai-history.jsonl still has everything)", "info")
  end
  showAll("<" .. who .. "> ." .. line, nil)
  game.note("ai asked", who .. ": " .. line)
  S.inbox[#S.inbox + 1] = {text = who .. " (to you): " .. line, wake = true}
  S.lastSaid, S.nudged, S.starts = nil, false, 0
  S.acted, S.finishWarned = false, false
  S.lastAsk = who .. " asked \"" .. (#line > 200 and (line:sub(1, 200) .. "...") or line) .. "\""
  S.job = (S.job or 0) + 1
  if not S.world then return showAll("[AI] open a world first", "error", who) end
  if S.status == "idle" or S.status == "waiting" then startTurn() end
end

game.on("chat", function(who, msg)
  if not msg:match("^%.[^%.]") and msg ~= "." then return true end
  if not game.hosting() then
    game.send("ai ask", msg:sub(2))  -- the host's AI hears it
    return false
  end
  ask(who, msg:sub(2))
  return false
end)

game.on("net", function(from, ch, data)
  if ch == "ai ask" and game.hosting() then
    ask(from, data)
  elseif ch == "ai line" and not game.hosting() then
    local j = game.unjson(data)
    if type(j) == "table" and (j.to == "" or j.to:lower() == myName():lower()) then
      showHere(j.text, j.kind ~= "" and j.kind or nil)
    end
  elseif ch == "ai live" and not game.hosting() then
    local j = game.unjson(data)
    if type(j) == "table" then game.chat_live(j.title or "", j.text or "") end
  end
end)

-- a command for behaviours and command blocks: wakes the AI with a message
game.command{
  name = "wake ai", synonyms = {"ai wake", "tell ai", "ask ai"},
  help = "wakes the AI helper with a message (from a behaviour or a command block: what happened)",
  object = "text", object_required = true, object_help = "message",
  examples = {"wake ai \"someone is at the gate\""},
  run = function(ctx, args)
    local t = type(args.object) == "table" and table.concat(args.object, " ") or tostring(args.object or "")
    game.note("ai wake", (ctx.player and (ctx.player .. ": ") or "") .. t)
    return "the AI will hear it"
  end,
}

-- ------------------------------------------------------------------ the game log: waking, and what was said
local function matches(w, e)
  if w.kinds ~= "" then
    local ok = false
    for k in w.kinds:gmatch("[^,]+") do ok = ok or k:match("^%s*(.-)%s*$") == e.kind end
    if not ok then return false end
  elseif NOISE[e.kind] then
    return false
  end
  if w.match == "" then return true end
  if w.pattern then
    local ok, r = pcall(string.find, e.text:lower(), w.match)
    return ok and r ~= nil
  end
  return e.text:lower():find(w.match, 1, true) ~= nil
end

local pollAt = 0
local function poll()
  if not S.world or not game.hosting() then return end
  local evs, last = game.events(S.logSeq or 0, 2000)
  if not S.logSeq then S.logSeq = last return end  -- (what came before the world opened is not news)
  S.logSeq = last
  local gone = {}
  for _, e in ipairs(evs) do
    if e.kind == "chat" then
      S.inbox[#S.inbox + 1] = {text = "(chat) " .. e.text}
    elseif e.kind == "ai wake" then
      S.inbox[#S.inbox + 1] = {text = "(wake ai) " .. e.text, wake = true}
      S.wakeAt = S.wakeAt or S.clock + 0.5
    elseif e.kind == "behaviour error" then
      S.inbox[#S.inbox + 1] = {text = "(behaviour error) " .. e.text, wake = true}
      S.wakeAt = S.wakeAt or S.clock + 2
    end
    for _, w in ipairs(S.wakes) do
      if not gone[w.id] and matches(w, e) then
        S.inbox[#S.inbox + 1] = {text = "(wake rule " .. w.id .. (w.note ~= "" and (", " .. w.note) or "") .. ") " ..
          e.kind .. ": " .. e.text, wake = true}
        S.wakeAt = S.wakeAt or S.clock + 0.5
        if w.effort and (S.status == "idle" or S.status == "waiting") then S.nextEffort = w.effort end
        if w.once then gone[w.id] = true end
      end
    end
  end
  if next(gone) then
    local kept = {}
    for _, w in ipairs(S.wakes) do if not gone[w.id] then kept[#kept + 1] = w end end
    S.wakes = kept
    save()
  end
  if #S.inbox > 200 then  -- (only the newest matter)
    local kept = {}
    for i = #S.inbox - 149, #S.inbox do kept[#kept + 1] = S.inbox[i] end
    S.inbox = kept
  end
end

S.clock = 0
game.on("tick", function(dt)
  S.clock = S.clock + dt
  if S.clock < pollAt then return end
  pollAt = S.clock + 0.25
  poll()
  local resting = S.status == "idle" or S.status == "waiting"
  if resting and S.wakeAt and S.clock >= S.wakeAt then
    S.wakeAt = nil
    startTurn()
  elseif S.status == "waiting" and S.waitUntil and S.clock >= S.waitUntil then
    S.inbox[#S.inbox + 1] = {text = "(your wait is over)"}
    S.waitUntil = nil
    startTurn()
  end
end)

game.on("world_loaded", function()
  local clockNow = S.clock
  fresh()
  S.clock = clockNow
  S.world = true
  if not game.hosting() then return end
  load()
  game.run("help", {quiet = true, on_done = function(j)
    local out = j.output or {}
    if #out > 0 then S.help = table.concat(out, "\n") end
  end})
end)

