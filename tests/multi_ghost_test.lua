local clients, queue = {}, {}
local reorderChunks, heldChunk, droppedChunk = false, nil, false
local dropOneChunk, dataPackets = false, 0
local FRAME = '<fffhhhiiiHH'
local function replay(x, level, count)
    return 'TTG1' .. string.pack('<I4', count) .. string.rep(
        string.pack(FRAME, x, 20, 30, 0, 300, 0, 72, 4, 5, level, 1), count)
end

local function make_client(global, savedFiles)
    local e = setmetatable({}, { __index = _G })
    local hooks, objects, files, saved = {}, {}, {}, {}
    local behavior
    local fs = {}
    setmetatable(fs, { __index = function(_, key)
        if key == 'numFiles' then local n = 0; for _ in pairs(files) do n = n + 1 end; return n end
    end })
    function fs:get_filename(index)
        local names = {}; for name in pairs(files) do names[#names + 1] = name end
        table.sort(names); return names[index + 1]
    end
    function fs:get_file(path) return files[path] end
    for path, data in pairs(savedFiles) do
        files[path] = { data = data, size = #data,
            rewind = function() return true end,
            read_bytes = function(self) return self.data end }
    end
    e.mod_fs_get = function() return fs end
    e.mod_fs_create = function() return fs end
    e.mod_storage_load = function(key) return saved[key] end
    e.mod_storage_save = function(key, value) saved[key] = value end
    e.gNetworkPlayers = { [0] = { globalIndex = global, currCourseNum = 1, currLevelNum = 1, currAreaIndex = 1, currActNum = 1 } }
    e.gLevelValues = { useGlobalStarIds = 0 }
    e.MAX_PLAYERS = 16
    e.OBJ_LIST_DEFAULT, e.OBJ_FLAG_UPDATE_GFX_POS_AND_ANGLE = 1, 2
    e.GRAPH_RENDER_INVISIBLE, e.E_MODEL_MARIO = 4, 1
    e.HOOK_ON_LEVEL_INIT, e.HOOK_MARIO_UPDATE, e.HOOK_ON_INTERACT, e.HOOK_ON_DEATH, e.HOOK_ON_HUD_RENDER = 1, 2, 3, 4, 5
    e.HOOK_UPDATE, e.HOOK_ON_PACKET_BYTESTRING_RECEIVE = 6, 7
    e.HOOK_ON_RESTART_COURSE = 8
    e.COURSE_NONE, e.LEVEL_ENDING, e.INTERACT_STAR_OR_KEY, e.id_bhvBowserKey = 0, 99, 12, 2
    e.RESOLUTION_N64, e.FONT_NORMAL = 1, 1
    e.hook_event = function(id, fn) hooks[id] = fn end
    e.hook_chat_command = function() end
    e.hook_behavior = function(_, _, _, init, loop) behavior = { init = init, loop = loop }; return 1 end
    e.obj_scale = function() end
    e.obj_mark_for_deletion = function(obj) obj.deleted = true end
    e.obj_get_first_with_behavior_id = function()
        for _, obj in ipairs(objects) do if not obj.deleted then return obj end end
    end
    e.obj_get_next_with_same_behavior_id = function(obj)
        local found = false
        for _, item in ipairs(objects) do
            if found and not item.deleted then return item end
            if item == obj then found = true end
        end
    end
    e.spawn_non_sync_object = function(_, _, _, _, _, setup)
        local obj = { header = { gfx = { node = { flags = 0 }, animInfo = {} } } }
        if setup then setup(obj) end
        behavior.init(obj)
        objects[#objects + 1] = obj
        return obj
    end
    e.get_mario_vanilla_animation = function(id) if id == 72 then return { loopEnd = 100 } end end
    e.get_area_update_counter = function() return 42 end
    e.djui_hud_set_resolution = function() end
    e.djui_hud_set_font = function() end
    e.djui_hud_set_color = function() end
    e.djui_hud_print_text = function() end
    e.play_race_fanfare = function() end
    e.ACT_STAR_DANCE_EXIT, e.ACT_STAR_DANCE_NO_EXIT, e.ACT_STAR_DANCE_WATER, e.ACT_FALL_AFTER_STAR_GRAB = 101, 102, 103, 104
    e.network_send_bytestring_to = function(index, reliable, data)
        assert(reliable and #data <= 2985)
        local peer = assert(e.gNetworkPlayers[index])
        local packet = { to = peer.globalIndex, data = data }
        if data:sub(1, 5) == 'TTM1D' then
            dataPackets = dataPackets + 1
            local _, _, _, _, frames, seq = string.unpack('<I1I2I4I1I4I2', data, 6)
            if dropOneChunk and not droppedChunk and seq == 1 then droppedChunk = true; return end
            if reorderChunks and frames * string.packsize(FRAME) > 1020 then
                if seq == 1 and not heldChunk then heldChunk = packet; return end
                if seq == 2 and heldChunk and heldChunk.to == packet.to then
                    queue[#queue + 1] = heldChunk
                    queue[#queue + 1] = heldChunk -- duplicate delivery
                    heldChunk = nil
                end
            end
        end
        queue[#queue + 1] = packet
    end
    assert(loadfile('mods/time-trial.lua', 't', e))()
    local mario = { playerIndex = 0, marioObj = { header = { gfx = {
        pos = { x = 1, y = 2, z = 3 }, angle = { x = 0, y = 0, z = 0 },
        animInfo = { animID = 72, animFrame = 4, animYTrans = 5 },
    } } } }
    local client = { env = e, hooks = hooks, objects = objects, mario = mario,
        render = function() for _, obj in ipairs(objects) do if not obj.deleted then behavior.loop(obj) end end end }
    clients[global] = client
    return client
end

local function connect(a, b, index)
    a.env.gNetworkPlayers[index] = { connected = true, globalIndex = b.env.gNetworkPlayers[0].globalIndex, currCourseNum = b.env.gNetworkPlayers[0].currCourseNum }
end
local function deliver_reversed()
    local pending = queue; queue = {}
    for i = #pending, 1, -1 do
        local packet = pending[i]
        local target = clients[packet.to]
        if target then target.hooks[target.env.HOOK_ON_PACKET_BYTESTRING_RECEIVE](packet.data) end
    end
end
local function step(list)
    for _, c in ipairs(list) do c.hooks[c.env.HOOK_UPDATE]() end
    deliver_reversed()
    for _, c in ipairs(list) do c.hooks[c.env.HOOK_MARIO_UPDATE](c.mario); c.render() end
end
local function positions(client)
    local found = {}
    for _, obj in ipairs(client.objects) do
        if not obj.deleted and obj.oPosX then found[string.format('%d:%d', obj.globalPlayerIndex, obj.oPosX)] = true end
    end
    return found
end

local a = make_client(7, { ['ghost-1-0.bin'] = replay(100, 1, 80), ['ghost-1-1.bin'] = replay(200, 1, 80) })
local b = make_client(8, { ['ghost-1-0.bin'] = replay(300, 1, 80), ['ghost-1-1.bin'] = replay(400, 1, 80), ['ghost-1-2.bin'] = 'TTG1bad' })
connect(a, b, 1); connect(b, a, 1)
a.hooks[a.env.HOOK_ON_LEVEL_INIT](); b.hooks[b.env.HOOK_ON_LEVEL_INIT]()
reorderChunks = true
for _ = 1, 12 do step({a, b}) end
local pa, pb = positions(a), positions(b)
for _, key in ipairs({'7:100', '7:200', '8:300', '8:400'}) do assert(pa[key] and pb[key], key) end
-- Restarting one player requests a fresh copy of each connected player's ghosts.
a.hooks[a.env.HOOK_ON_RESTART_COURSE]()
for _, obj in ipairs(a.objects) do obj.deleted = true end -- level reload
a.hooks[a.env.HOOK_ON_LEVEL_INIT]()
for _ = 1, 12 do step({a, b}) end
pa = positions(a)
for _, key in ipairs({'7:100', '7:200', '8:300', '8:400'}) do assert(pa[key], key) end
-- Invalid or truncated packets do not crash or change the local recordings.
a.hooks[a.env.HOOK_ON_PACKET_BYTESTRING_RECEIVE]('TTM1D')
a.hooks[a.env.HOOK_ON_PACKET_BYTESTRING_RECEIVE]('TTM1E\0')
a.hooks[a.env.HOOK_ON_PACKET_BYTESTRING_RECEIVE]('TTM1D' .. string.pack('<I1I2I4I1I4I2', 8, 1, 1, 6, 18001, 1) .. 'x')
a.hooks[a.env.HOOK_ON_PACKET_BYTESTRING_RECEIVE]('TTM1D' .. string.pack('<I1I2I4I1I4I2', 8, 1, 999, 6, 1, 1) .. string.rep('x', 34))
local c = make_client(9, { ['ghost-1-0.bin'] = replay(500, 1, 80) })
connect(a, c, 2); connect(b, c, 2); connect(c, a, 1); connect(c, b, 2)
c.hooks[c.env.HOOK_ON_LEVEL_INIT]()
for _ = 1, 16 do step({a, b, c}) end
assert(positions(a)['9:500'] and positions(b)['9:500'])
local pc = positions(c)
for _, key in ipairs({'7:100', '7:200', '8:300', '8:400', '9:500'}) do assert(pc[key], key) end
reorderChunks = false
-- A disconnected player's ghosts are removed; the other ghosts remain.
a.env.gNetworkPlayers[2].connected = false
b.env.gNetworkPlayers[2].connected = false
step({a, b})
assert(not positions(a)['9:500'] and positions(a)['8:300'])
-- Reconnecting the same player starts a fresh transfer without duplicate ghosts.
connect(a, c, 2); connect(b, c, 2)
for _ = 1, 16 do step({a, b, c}) end
assert(positions(a)['9:500'])
local reconnected = 0
for _, obj in ipairs(a.objects) do if not obj.deleted and obj.globalPlayerIndex == 9 then reconnected = reconnected + 1 end end
assert(reconnected == 1)
-- A lost chunk is recovered by a later request, without duplicating the ghost.
clients, queue, heldChunk, droppedChunk = {}, {}, nil, false
dropOneChunk = true
local d = make_client(11, {})
local f = make_client(12, { ['ghost-1-0.bin'] = replay(600, 1, 2000) })
connect(d, f, 1); connect(f, d, 1)
d.hooks[d.env.HOOK_ON_LEVEL_INIT](); f.hooks[f.env.HOOK_ON_LEVEL_INIT]()
for _ = 1, 1150 do step({d, f}) end
assert(droppedChunk and positions(d)['12:600'])
local count = 0
for _, obj in ipairs(d.objects) do if not obj.deleted and obj.globalPlayerIndex == 12 then count = count + 1 end end
assert(count == 1)
-- Maximum-length recordings are split into bounded packets and reassembled.
clients, queue = {}, {}
dropOneChunk = false
local g = make_client(21, {})
local h = make_client(22, { ['ghost-1-6.bin'] = replay(700, 1, 18000) })
connect(g, h, 1); connect(h, g, 1)
g.hooks[g.env.HOOK_ON_LEVEL_INIT](); h.hooks[h.env.HOOK_ON_LEVEL_INIT]()
for _ = 1, 650 do step({g, h}) end
assert(positions(g)['22:700'])
-- Every truncated prefix of a valid data packet must be rejected safely.
local packet = 'TTM1D' .. string.pack('<I1I2I4I1I4I2', 22, 1, 1, 9, 1, 1)
    .. string.rep('x', string.packsize(FRAME))
for size = 0, #packet - 1 do
    assert(pcall(g.hooks[g.env.HOOK_ON_PACKET_BYTESTRING_RECEIVE], packet:sub(1, size)))
end
-- A finished attempt cancels a long transfer, even if cancel arrives first.
clients, queue, dataPackets = {}, {}, 0
local j = make_client(23, {})
local k = make_client(24, { ['ghost-1-0.bin'] = replay(800, 1, 18000) })
connect(j, k, 1); connect(k, j, 1)
j.hooks[j.env.HOOK_ON_LEVEL_INIT](); k.hooks[k.env.HOOK_ON_LEVEL_INIT]()
j.hooks[j.env.HOOK_UPDATE]() -- enqueue request
j.hooks[j.env.HOOK_ON_DEATH]() -- enqueue cancellation after request
deliver_reversed() -- cancellation is received first
for _ = 1, 10 do step({j, k}) end
assert(dataPackets == 0)
-- A delayed request cannot replace a newer transfer.
queue = {}
k.hooks[k.env.HOOK_ON_PACKET_BYTESTRING_RECEIVE]('TTM1R' .. string.pack('<I1I2I4', 23, 1, 100))
k.hooks[k.env.HOOK_ON_PACKET_BYTESTRING_RECEIVE]('TTM1R' .. string.pack('<I1I2I4', 23, 1, 99))
k.hooks[k.env.HOOK_UPDATE]()
local sentToken
for _, packet in ipairs(queue) do
    if packet.data:sub(1, 5) == 'TTM1D' then
        local _, _, token = string.unpack('<I1I2I4', packet.data, 6)
        sentToken = token
    end
end
assert(sentToken == 100)

-- Requests for a course the requesting peer has not entered are ignored.
queue = {}
k.env.gNetworkPlayers[1].connected = false
k.hooks[k.env.HOOK_UPDATE]()
k.env.gNetworkPlayers[1].connected = true
k.hooks[k.env.HOOK_ON_PACKET_BYTESTRING_RECEIVE]('TTM1R' .. string.pack('<I1I2I4', 23, 2, 42))
k.hooks[k.env.HOOK_UPDATE]()
for _, packet in ipairs(queue) do assert(packet.data:sub(1, 5) ~= 'TTM1D' and packet.data:sub(1, 5) ~= 'TTM1E') end
print('Multi-ghost session tests passed')
