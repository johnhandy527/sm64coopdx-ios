-- name: Time Trial
-- description: Race local and session players' best ghosts for each course.
-- incompatible: gamemode

local attempt = nil
local pendingRaceFanfare = false
local result = nil
local actSelect = nil

-- Ghosts are local visual replays, sampled at the same 30 Hz as the timer.
-- The PC port's .m64 files contain controller input, not ghost positions.
local GHOST_HEADER = 'TTG1'
local GHOST_FRAME = '<fffhhhiiiHH'
local GHOST_FRAME_SIZE = string.packsize(GHOST_FRAME)
local GHOST_MAX_FRAMES = 18000 -- 10 minutes; longer times are still saved.
local GHOST_TMP = 'ghost-pending.bin'
local LEGACY_FILE = 'legacy-ghosts.bin'
local LEGACY_BASE = 0x80400000
local LEGACY_TABLE_END = 0x3F8
local LEGACY_FRAME = '>fi2I2fI1I1I2'
local LEGACY_FRAME_SIZE = 16
-- Demonstration paths, not recordings of completed runs. Coordinates and
-- times are illustrative and can be replaced with actual developer replays.
-- Each waypoint is {frame, x, approximate floor height, z}.
local DEVELOPER_GHOST_FLAG = 0x10000 -- also used by mario_misc.c
local SAMPLE_STEP_CYCLE_DISTANCE = 190
local SAMPLE_FLOOR_TOLERANCE = 320
local DEVELOPER_SAMPLES = {
    [0] = { count = 2100, points = {
        {1, -6558, 0, 6464}, {330, -4200, 0, 4500},
        -- Follow the mountain road used by Koopa, rather than cutting up
        -- the side of the mountain between widely spaced points.
        {490, -2720, 0, 1120}, {540, -1720, 0, 120},
        {640, 560, 630, -840}, {735, 2700, 1571, -1500},
        {880, 6240, 1943, -3500}, {985, 6380, 2066, -6180},
        {1100, 4000, 2390, -7720}, {1280, -120, 2608, -5515},
        {1310, -180, 2641, -4860}, {1380, 580, 2769, -3380},
        {1450, 2216, 2900, -2126}, {1500, 3167, 2965, -1870},
        {1580, 4880, 3037, -3416}, {1670, 5020, 3181, -5760},
        {1750, 3940, 3514, -6800}, {1840, 1290, 3768, -5793},
        {1920, 1150, 3900, -3670}, {2000, 2980, 4046, -2930},
        {2055, 4180, 4242, -4220},
        {2100, 1636, 4242, -5567},
    } },
    [5] = { count = 1350, points = {
        {1, -6558, 0, 6464}, {300, -4200, 0, 4500},
        {600, -1500, 0, 2000}, {900, 0, 500, 1000},
        {1350, 1550, 1200, 300},
    } },
}

local function developer_sample(course, level, area, star)
    if course ~= COURSE_BOB or level ~= LEVEL_BOB or area ~= 1 then return nil end
    local sample = DEVELOPER_SAMPLES[star]
    if not sample then return nil end
    return { developer = true, sample = sample, count = sample.count, star = star, level = level, area = area }
end

local function sample_position(sample, frame)
    local points = sample.points
    local distance = 0
    for i = 2, #points do
        local a, b = points[i - 1], points[i]
        local dx, dz = b[2] - a[2], b[4] - a[4]
        local length = math.sqrt(dx * dx + dz * dz)
        if frame <= b[1] then
            local t = (frame - a[1]) / (b[1] - a[1])
            local yaw = math.floor(math.atan(dx, dz) * 32768 / math.pi)
            return a[2] + dx * t, a[3] + (b[3] - a[3]) * t,
                a[4] + dz * t, yaw, distance + length * t
        end
        distance = distance + length
    end
end

local function ghost_path(course, star)
    return string.format('ghost-%d-%d.bin', course, star)
end

local function load_ghost(course, star)
    local fs = mod_fs_get()
    if not fs then return nil end
    local file = fs:get_file(ghost_path(course, star))
    if not file or file.size < 8 or file.size > 8 + GHOST_MAX_FRAMES * GHOST_FRAME_SIZE then return nil end
    if not file:rewind() then return nil end
    local data = file:read_bytes(file.size)
    if not data or #data ~= file.size or data:sub(1, 4) ~= GHOST_HEADER then return nil end
    local count = string.unpack('<I4', data, 5)
    if count == 0 or count > GHOST_MAX_FRAMES or #data ~= 8 + count * GHOST_FRAME_SIZE then return nil end
    return { data = data, count = count, star = star }
end

-- Find every saved star, including global star IDs used by custom courses.
local function course_stars(course)
    local fs = mod_fs_get()
    if not fs then return {} end
    local stars = {}
    for index = 0, fs.numFiles - 1 do
        local name = fs:get_filename(index)
        local fileCourse, star
        if name then fileCourse, star = name:match('^ghost%-(%d+)%-(%d+)%.bin$') end
        fileCourse, star = tonumber(fileCourse), tonumber(star)
        if fileCourse == course and star and star >= 0 and star <= 255 and name == ghost_path(course, star) then
            stars[#stars + 1] = star
        end
    end
    table.sort(stars)
    return stars
end

local function load_course_ghosts(course)
    local stars = course_stars(course)
    local ghosts = {}
    for _, star in ipairs(stars) do
        local ghost = load_ghost(course, star)
        if ghost then ghosts[#ghosts + 1] = ghost end
    end
    return ghosts
end

-- The supplied MIPS code indexes 8-byte records at 0x80400000 and uses
-- absolute N64 RAM pointers to 16-byte, big-endian frame records.
local function load_legacy_ghost(level, area, act)
    local fs = mod_fs_get()
    if not fs then return nil end
    local file = fs:get_file(LEGACY_FILE)
    if not file or file.size < 0x400 or file.size > 0x400000 or not file:rewind() then return nil end
    local data = file:read_bytes(file.size)
    if not data or #data ~= file.size then return nil end
    for offset = 0, LEGACY_TABLE_END - 8, 8 do
        local entryLevel, entryAct, count, pointer = string.unpack('>I1I1I2I4', data, offset + 1)
        if entryLevel == 0 and entryAct == 0 and count == 0 then return nil end
        if entryLevel == level and entryAct == act then
            local start = pointer - LEGACY_BASE
            if count == 0 or count > GHOST_MAX_FRAMES or start < 0x400 or start % 16 ~= 0
                or start + count * LEGACY_FRAME_SIZE > #data then return nil end
            return { data = data, count = count, start = start + 1, level = level, area = area, legacy = true }
        end
    end
    return nil
end

local function save_ghost(course, star, frames)
    local fs = mod_fs_get() or mod_fs_create()
    if not fs or #frames == 0 then return false end
    local pending = fs:get_file(GHOST_TMP) or fs:create_file(GHOST_TMP, false)
    if not pending or not pending:rewind() or not pending:erase(pending.size) then return false end
    local data = GHOST_HEADER .. string.pack('<I4', #frames) .. table.concat(frames)
    if not pending:write_bytes(data) then
        fs:delete_file(GHOST_TMP)
        return false
    end
    if not fs:move_file(GHOST_TMP, ghost_path(course, star), true) then return false end
    return fs:save()
end

local function ghost_init(obj)
    obj.oFlags = OBJ_FLAG_UPDATE_GFX_POS_AND_ANGLE
    obj.oIntangibleTimer = -1
    obj.globalPlayerIndex = gNetworkPlayers[0].globalIndex
    obj.header.gfx.node.flags = obj.header.gfx.node.flags | GRAPH_RENDER_INVISIBLE
    obj_scale(obj, 1.0)
end

local function ghost_loop(obj)
    local replay = attempt and attempt.ghosts[obj.oBehParams & 0xFFFF]
    if not replay or replay.removed then
        obj_mark_for_deletion(obj)
        return
    end
    obj.globalPlayerIndex = replay.owner or gNetworkPlayers[0].globalIndex
    local frame = attempt.frames
    if frame < 1 or frame > replay.count then
        obj.header.gfx.node.flags = obj.header.gfx.node.flags | GRAPH_RENDER_INVISIBLE
        return
    end
    local x, y, z, pitch, yaw, roll, anim, animFrame, animYTrans, level, area
    local np = gNetworkPlayers[0]
    local animation
    if replay.developer then
        level, area = replay.level, replay.area
        if level ~= np.currLevelNum or area ~= np.currAreaIndex then
            obj.header.gfx.node.flags = obj.header.gfx.node.flags | GRAPH_RENDER_INVISIBLE
            return
        end
        local distance
        x, y, z, yaw, distance = sample_position(replay.sample, frame)
        local floor = x and find_floor_height(x, y + SAMPLE_FLOOR_TOLERANCE, z)
        anim = MARIO_ANIM_WALKING
        animation = get_mario_vanilla_animation(anim)
        if not floor or floor <= gLevelValues.floorLowerLimit or math.abs(floor - y) > SAMPLE_FLOOR_TOLERANCE
            or not animation or animation.loopEnd <= animation.loopStart then
            obj.header.gfx.node.flags = obj.header.gfx.node.flags | GRAPH_RENDER_INVISIBLE
            return
        end
        local cycle = (distance % SAMPLE_STEP_CYCLE_DISTANCE) / SAMPLE_STEP_CYCLE_DISTANCE
        animFrame = animation.loopStart + math.floor(cycle * (animation.loopEnd - animation.loopStart))
        -- Use the same root translation as normal Mario (init_mario).
        y, pitch, roll, animYTrans = floor, 0, 0, 0xBD
    elseif replay.legacy then
        local marker
        x, y, yaw, z, marker, anim, animFrame = string.unpack(
            LEGACY_FRAME, replay.data, replay.start + (frame - 1) * LEGACY_FRAME_SIZE)
        if marker ~= 0 then
            obj.header.gfx.node.flags = obj.header.gfx.node.flags | GRAPH_RENDER_INVISIBLE
            return
        end
        if yaw >= 0x8000 then yaw = yaw - 0x10000 end
        pitch, roll, animYTrans, level, area = 0, 0, 0, replay.level, replay.area
    else
        x, y, z, pitch, yaw, roll, anim, animFrame, animYTrans, level, area = string.unpack(
            GHOST_FRAME, replay.data, 9 + (frame - 1) * GHOST_FRAME_SIZE)
    end
    animation = animation or (anim >= 0 and anim < 1024 and get_mario_vanilla_animation(anim) or nil)
    if level ~= np.currLevelNum or area ~= np.currAreaIndex or not animation
        or animFrame < 0 or animFrame >= animation.loopEnd or animYTrans < -32768 or animYTrans > 32767
        or x ~= x or y ~= y or z ~= z or math.abs(x) > 100000 or math.abs(y) > 100000 or math.abs(z) > 100000 then
        obj.header.gfx.node.flags = obj.header.gfx.node.flags | GRAPH_RENDER_INVISIBLE
        return
    end
    obj.header.gfx.node.flags = obj.header.gfx.node.flags & ~GRAPH_RENDER_INVISIBLE
    obj.oPosX, obj.oPosY, obj.oPosZ = x, y, z
    obj.oFaceAnglePitch, obj.oFaceAngleYaw, obj.oFaceAngleRoll = pitch, yaw, roll
    local info = obj.header.gfx.animInfo
    info.curAnim, info.animID, info.animFrame = animation, anim, animFrame
    info.animAccel, info.animYTrans, info.animTimer = 0, animYTrans, get_area_update_counter()
end

local ghost_behavior = hook_behavior(nil, OBJ_LIST_DEFAULT, true, ghost_init, ghost_loop, 'bhvTimeTrialGhost')

local function record_frame(m)
    if not attempt.recording then return end
    if not m.marioObj then attempt.recording = nil; return end
    local gfx = m.marioObj.header.gfx
    local np = gNetworkPlayers[0]
    if np.currLevelNum < 0 or np.currLevelNum > 65535 or np.currAreaIndex < 0 or np.currAreaIndex > 65535 then
        attempt.recording = nil
        return
    end
    if #attempt.recording >= GHOST_MAX_FRAMES then
        attempt.recording = nil
        return
    end
    local pos, angle, info = gfx.pos, gfx.angle, gfx.animInfo
    attempt.recording[#attempt.recording + 1] = string.pack(GHOST_FRAME, pos.x, pos.y, pos.z,
        angle.x, angle.y, angle.z, info.animID, info.animFrame, info.animYTrans, np.currLevelNum, np.currAreaIndex)
end

local function time_string(frames)
    local centiseconds = math.floor(frames * 100 / 30)
    return string.format('%d:%02d.%02d', math.floor(centiseconds / 6000),
        math.floor(centiseconds / 100) % 60, centiseconds % 100)
end

-- Exchange recorded local ghosts only with players in the current session.
-- Each packet is below the engine's bytestring limit; received data is never saved.
local NET_MAGIC, NET_CHUNK, NET_LIMIT = 'TTM1', 1020, 32 * 1024 * 1024
local netTick, attemptSerial, nextPeer = 0, 0, 0
local outgoing, recentRequests = {}, {}

local function peer_index(global)
    for i = 1, MAX_PLAYERS - 1 do
        local player = gNetworkPlayers[i]
        if player and player.connected and player.globalIndex == global then return i end
    end
    return nil
end

local function send_request(index, peer)
    local me = gNetworkPlayers[0]
    network_send_bytestring_to(index, true, NET_MAGIC .. 'R' .. string.pack('<I1I2I4',
        me.globalIndex, attempt.course, peer.token))
    peer.lastRequest, peer.tries = netTick, peer.tries + 1
end

local function receive_ghost_packet(data)
    if type(data) ~= 'string' or #data < 5 or data:sub(1, 4) ~= NET_MAGIC then return end
    local kind = data:sub(5, 5)
    if kind == 'R' or kind == 'X' then
        if #data ~= 12 then return end
        local sender, course, token = string.unpack('<I1I2I4', data, 6)
        local index = peer_index(sender)
        if not index or course == COURSE_NONE then return end
        if kind == 'R' and gNetworkPlayers[index].currCourseNum ~= course then return end
        local recent = recentRequests[sender]
        if recent and token ~= recent.token then
            local distance = (token - recent.token) % 0x100000000
            if distance >= 0x80000000 then return end
            recent = nil
        end
        if recent and recent.course ~= course then return end
        if not recent then
            recent = { course = course, token = token, cancelled = false }
            recentRequests[sender] = recent
            outgoing[sender] = nil
        end
        local job = outgoing[sender]
        if kind == 'X' then
            recent.cancelled = true
            if job and job.course == course and job.token == token then outgoing[sender] = nil end
            return
        end
        if recent.cancelled then return end
        if job and job.course == course and job.token == token then return end
        outgoing[sender] = { course = course, token = token, stars = course_stars(course), index = 1, sent = 0 }
        return
    end
    if not attempt or (kind ~= 'D' and kind ~= 'E') then return end
    if #data < 12 then return end
    local sender, course, token = string.unpack('<I1I2I4', data, 6)
    local peer = attempt.peers[sender]
    if not peer or not peer_index(sender) or course ~= attempt.course or token ~= peer.token then return end
    peer.lastData = netTick
    if kind == 'E' then
        if #data ~= 14 then return end
        local count = string.unpack('<I2', data, 13)
        if count > 256 then return end
        peer.expected = count
        return
    end
    if #data < 19 then return end
    local star, frames, seq = string.unpack('<I1I4I2', data, 13)
    if frames < 1 or frames > GHOST_MAX_FRAMES then return end
    local bytes = frames * GHOST_FRAME_SIZE
    local chunks = math.ceil(bytes / NET_CHUNK)
    if seq < 1 or seq > chunks then return end
    local expectedSize = math.min(NET_CHUNK, bytes - (seq - 1) * NET_CHUNK)
    if #data ~= 19 + expectedSize then return end
    local file = peer.files[star]
    if not file then
        if peer.bytes + bytes > NET_LIMIT then return end
        file = { frames = frames, chunks = chunks, parts = {}, received = 0 }
        peer.files[star], peer.bytes = file, peer.bytes + bytes
    end
    if file.frames ~= frames or file.done or file.parts[seq] then return end
    file.parts[seq], file.received = data:sub(20), file.received + 1
    if file.received == chunks then
        local raw = table.concat(file.parts)
        if #raw ~= bytes then return end
        file.parts, file.done = nil, true
        peer.completed = peer.completed + 1
        local ghost = {
            data = GHOST_HEADER .. string.pack('<I4', frames) .. raw,
            count = frames, star = star, owner = sender,
        }
        local slot = #attempt.ghosts + 1
        for i, old in ipairs(attempt.ghosts) do
            if old.removed then slot = i; break end
        end
        attempt.ghosts[slot] = ghost
    end
end

local function update_ghost_network()
    netTick = netTick + 1
    if attempt then
        local connected = {}
        for i = 1, MAX_PLAYERS - 1 do
            local player = gNetworkPlayers[i]
            if player and player.connected then
                local global = player.globalIndex
                connected[global] = true
                local peer = attempt.peers[global]
                if not peer then
                    attemptSerial = (attemptSerial % 0xFFFFFFFF) + 1
                    peer = { token = attemptSerial, files = {}, bytes = 0, completed = 0, tries = 0, lastData = netTick }
                    attempt.peers[global] = peer
                    send_request(i, peer)
                elseif (not peer.expected or peer.completed < peer.expected)
                    and peer.tries < 5 and netTick - math.max(peer.lastData, peer.lastRequest) >= 180 then
                    send_request(i, peer)
                end
            end
        end
        for global in pairs(attempt.peers) do
            if not connected[global] then
                attempt.peers[global] = nil
                for _, ghost in ipairs(attempt.ghosts) do
                    if ghost.owner == global then ghost.removed, ghost.data = true, nil end
                end
            end
        end
    end
    -- One chunk per update across all recipients limits traffic in large sessions.
    for n = 1, MAX_PLAYERS - 1 do
        local i = (nextPeer + n - 1) % (MAX_PLAYERS - 1) + 1
        local player = gNetworkPlayers[i]
        local job = player and player.connected and outgoing[player.globalIndex]
        if job and player.currCourseNum ~= job.course then
            outgoing[player.globalIndex] = nil
            job = nil
        end
        if job then
            nextPeer = i
            while not job.current and job.index <= #job.stars do
                job.current = load_ghost(job.course, job.stars[job.index])
                job.index = job.index + 1
                if job.current then job.seq, job.sent = 1, job.sent + 1 end
            end
            if not job.current then
                network_send_bytestring_to(i, true, NET_MAGIC .. 'E' .. string.pack('<I1I2I4I2',
                    gNetworkPlayers[0].globalIndex, job.course, job.token, job.sent))
                outgoing[player.globalIndex] = nil
            else
                local replay = job.current
                local start = 9 + (job.seq - 1) * NET_CHUNK
                local payload = replay.data:sub(start, start + NET_CHUNK - 1)
                network_send_bytestring_to(i, true, NET_MAGIC .. 'D' .. string.pack('<I1I2I4I1I4I2',
                    gNetworkPlayers[0].globalIndex, job.course, job.token, replay.star, replay.count, job.seq) .. payload)
                job.seq = job.seq + 1
                if start + #payload > #replay.data then job.current = nil end
            end
            break
        end
    end
    for global in pairs(outgoing) do
        if not peer_index(global) then outgoing[global] = nil end
    end
    for global in pairs(recentRequests) do
        if not peer_index(global) then recentRequests[global] = nil end
    end
end

local function finish_attempt()
    if not attempt then return end
    for global, peer in pairs(attempt.peers) do
        local index = peer_index(global)
        if index then
            network_send_bytestring_to(index, true, NET_MAGIC .. 'X' .. string.pack('<I1I2I4',
                gNetworkPlayers[0].globalIndex, attempt.course, peer.token))
        end
    end
    attempt = nil
end

local function on_level_init()
    actSelect = nil
    local np = gNetworkPlayers[0]
    local course = np.currCourseNum
    if course == COURSE_NONE or np.currLevelNum == LEVEL_ENDING then
        finish_attempt()
        pendingRaceFanfare = false
    elseif not attempt or attempt.course ~= course then
        finish_attempt()
        pendingRaceFanfare = false
        local selected = np.currActNum and np.currActNum - 1 or -1
        local source = mod_storage_load('ghost_source') or 'auto'
        local ghosts = source ~= 'imported' and load_course_ghosts(course) or {}
        local selectedGhost
        for _, ghost in ipairs(ghosts) do
            if ghost.star == selected then selectedGhost = ghost; break end
        end
        if not selectedGhost and source ~= 'local' then
            local imported = load_legacy_ghost(np.currLevelNum, np.currAreaIndex, np.currActNum)
            if imported then table.insert(ghosts, 1, imported) end
        end
        local developer = developer_sample(course, np.currLevelNum, np.currAreaIndex, selected)
        if developer then ghosts[#ghosts + 1] = developer end
        attempt = { course = course, frames = 0, recording = {}, ghosts = ghosts,
            peers = {}, developer = developer }
        result = nil
    end
end

local function mario_update(m)
    if m.playerIndex == 0 and pendingRaceFanfare then
        local dancing = m.action == ACT_STAR_DANCE_EXIT or m.action == ACT_STAR_DANCE_NO_EXIT
            or m.action == ACT_STAR_DANCE_WATER
        -- The star dance normally starts its own music. Play after that update;
        -- an airborne star grab reaches the dance only after Mario lands.
        if m.action ~= ACT_FALL_AFTER_STAR_GRAB and (not dancing or m.actionTimer > 0) then
            pendingRaceFanfare = false
            play_race_fanfare()
        end
    end
    if m.playerIndex == 0 and attempt then
        attempt.frames = attempt.frames + 1
        record_frame(m)
        local present = {}
        local obj = obj_get_first_with_behavior_id(ghost_behavior)
        while obj do
            local nextObj = obj_get_next_with_same_behavior_id(obj)
            local slot = obj.oBehParams & 0xFFFF
            if not attempt.ghosts[slot] or attempt.ghosts[slot].removed
                or attempt.frames > attempt.ghosts[slot].count or present[slot] then
                obj_mark_for_deletion(obj)
            else
                present[slot] = true
            end
            obj = nextObj
        end
        for slot, replay in ipairs(attempt.ghosts) do
            if not replay.removed and attempt.frames <= replay.count and not present[slot] then
                spawn_non_sync_object(ghost_behavior, E_MODEL_MARIO, 0, 0, 0, function(ghostObj)
                    ghostObj.oBehParams = slot | (replay.developer and DEVELOPER_GHOST_FLAG or 0)
                    ghostObj.globalPlayerIndex = replay.owner or gNetworkPlayers[0].globalIndex
                end)
            end
        end
    end
end

local function on_interact(m, obj, interaction, interacted)
    if not attempt or m.playerIndex ~= 0 or not interacted or interaction ~= INTERACT_STAR_OR_KEY
        or get_id_from_behavior(obj.behavior) == id_bhvBowserKey then return end

    local mask = gLevelValues.useGlobalStarIds ~= 0 and 0xFF or 0x1F
    local star = (obj.oBehParams >> 24) & mask
    local key = string.format('course_%d_star_%d', attempt.course, star)
    local best = tonumber(mod_storage_load(key))
    local frames = attempt.frames
    if not best or frames < best then
        best = frames
        mod_storage_save(key, tostring(frames))
    end
    local previousGhost = load_ghost(attempt.course, star)
    if attempt.recording and #attempt.recording == frames and frames > 0
        and (not previousGhost or frames < previousGhost.count)
        and save_ghost(attempt.course, star, attempt.recording) then
        mod_storage_save(string.format('course_%d_ghost_star', attempt.course), tostring(star))
    end
    local developer = developer_sample(attempt.course, gNetworkPlayers[0].currLevelNum,
        gNetworkPlayers[0].currAreaIndex, star)
    result = { frames = frames, best = best, developer = developer }
    pendingRaceFanfare = true
    finish_attempt()
end

local function on_death()
    finish_attempt()
    result = nil
    pendingRaceFanfare = false
end

-- The engine reports the selected act; cache file reads until the selection
-- changes so drawing the menu does not repeatedly load replay files.
local function on_act_select(course, level, selected, visibleStars)
    if selected < 0 or selected >= visibleStars or course == COURSE_NONE then
        actSelect = nil
        return
    end
    if actSelect and actSelect.course == course and actSelect.level == level and actSelect.star == selected then return end
    actSelect = { course = course, level = level, star = selected,
        personal = load_ghost(course, selected),
        developer = developer_sample(course, level, 1, selected) }
end

local function draw_ghost_icon(x, y, red, green, blue)
    djui_hud_set_color(red, green, blue, 255)
    djui_hud_render_rect(x + 1, y, 6, 1)
    djui_hud_render_rect(x, y + 1, 8, 5)
    djui_hud_render_rect(x, y + 6, 2, 2)
    djui_hud_render_rect(x + 3, y + 6, 2, 1)
    djui_hud_render_rect(x + 6, y + 6, 2, 2)
    djui_hud_set_color(0, 0, 0, 255)
    djui_hud_render_rect(x + 2, y + 2, 1, 1)
    djui_hud_render_rect(x + 5, y + 2, 1, 1)
end

local function draw_act_select()
    djui_hud_set_resolution(RESOLUTION_N64)
    djui_hud_set_font(FONT_NORMAL)
    djui_hud_set_color(0, 0, 0, 170)
    djui_hud_render_rect(5, 5, 125, 39)
    djui_hud_set_color(255, 255, 255, 255)
    djui_hud_print_text('STAR ' .. (actSelect.star + 1), 9, 7, 0.35)
    draw_ghost_icon(9, 18, actSelect.personal and 255 or 100, actSelect.personal and 255 or 100, actSelect.personal and 255 or 100)
    djui_hud_set_color(255, 255, 255, 255)
    djui_hud_print_text(actSelect.personal and ('GHOST ' .. time_string(actSelect.personal.count)) or 'NO SAVED GHOST', 21, 18, 0.35)
    draw_ghost_icon(9, 30, actSelect.developer and 255 or 100, actSelect.developer and 32 or 100, actSelect.developer and 32 or 100)
    djui_hud_set_color(255, 255, 255, 255)
    djui_hud_print_text(actSelect.developer and ('SAMPLE DEV ' .. time_string(actSelect.developer.count)) or 'NO DEV GHOST', 21, 30, 0.35)
end

local function on_hud_render()
    if actSelect then
        if obj_get_first_with_behavior_id(id_bhvActSelector) then
            draw_act_select()
            return
        end
        actSelect = nil
    end
    if not attempt and not result then return end
    djui_hud_set_resolution(RESOLUTION_N64)
    djui_hud_set_font(FONT_NORMAL)
    djui_hud_set_color(255, 255, 255, 255)
    local text = attempt and ('TIME ' .. time_string(attempt.frames))
        or ('TIME ' .. time_string(result.frames) .. '  BEST ' .. time_string(result.best))
    djui_hud_print_text(text, 8, 28, 0.5)
    local developer = attempt and attempt.developer or result and result.developer
    if developer then
        djui_hud_print_text('SAMPLE DEV ' .. time_string(developer.count), 8, 52, 0.5)
    end
    if attempt and #attempt.ghosts > 0 then
        local count, ghost = 0, nil
        for _, replay in ipairs(attempt.ghosts) do
            if not replay.removed then count, ghost = count + 1, ghost or replay end
        end
        local label = count > 1 and string.format('GHOSTS %d', count)
            or (ghost and ghost.legacy and 'GHOST IMPORTED' or (ghost and string.format('GHOST STAR %d', ghost.star + 1)))
        if ghost then djui_hud_print_text(label, 8, 40, 0.5) end
    end
end

hook_event(HOOK_UPDATE, update_ghost_network)
hook_event(HOOK_ON_PACKET_BYTESTRING_RECEIVE, receive_ghost_packet)
hook_event(HOOK_ON_LEVEL_INIT, on_level_init)
hook_event(HOOK_MARIO_UPDATE, mario_update)
hook_event(HOOK_ON_INTERACT, on_interact)
hook_event(HOOK_ON_DEATH, on_death)
-- Older versions of the game don't expose the restart event.
if HOOK_ON_RESTART_COURSE then hook_event(HOOK_ON_RESTART_COURSE, on_death) end
if HOOK_ON_ACT_SELECT then hook_event(HOOK_ON_ACT_SELECT, on_act_select) end
hook_event(HOOK_ON_HUD_RENDER, on_hud_render)

hook_chat_command('ghost', '[auto|local|imported] select ghost on next course entry', function(message)
    local source = message:lower():match('^%s*(%a+)%s*$')
    if source ~= 'auto' and source ~= 'local' and source ~= 'imported' then return false end
    mod_storage_save('ghost_source', source)
    djui_chat_message_create('Ghost source: ' .. source .. ' (next course entry)')
    return true
end)
