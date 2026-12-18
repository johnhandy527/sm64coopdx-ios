-- name: Time Trial
-- description: Race your fastest locally recorded ghost for each course and star.
-- incompatible: gamemode

local attempt = nil
local result = nil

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
    if not attempt or not attempt.ghost then
        obj_mark_for_deletion(obj)
        return
    end
    local replay, frame = attempt.ghost, attempt.frames
    if frame < 1 or frame > replay.count then
        obj.header.gfx.node.flags = obj.header.gfx.node.flags | GRAPH_RENDER_INVISIBLE
        return
    end
    local x, y, z, pitch, yaw, roll, anim, animFrame, animYTrans, level, area
    if replay.legacy then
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
    local np = gNetworkPlayers[0]
    local animation = anim >= 0 and anim < 1024 and get_mario_vanilla_animation(anim) or nil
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

local function on_level_init()
    local np = gNetworkPlayers[0]
    local course = np.currCourseNum
    if course == COURSE_NONE or np.currLevelNum == LEVEL_ENDING then
        attempt = nil
    elseif not attempt or attempt.course ~= course then
        local selected = np.currActNum and np.currActNum - 1 or -1
        local source = mod_storage_load('ghost_source') or 'auto'
        local ghost = source ~= 'imported' and selected >= 0 and load_ghost(course, selected) or nil
        if not ghost and source ~= 'local' then
            ghost = load_legacy_ghost(np.currLevelNum, np.currAreaIndex, np.currActNum)
        end
        if not ghost and source ~= 'imported' then
            local last = tonumber(mod_storage_load(string.format('course_%d_ghost_star', course)))
            ghost = last and load_ghost(course, last) or nil
        end
        attempt = { course = course, frames = 0, recording = {}, ghost = ghost }
        result = nil
    end
end

local function mario_update(m)
    if m.playerIndex == 0 and attempt then
        attempt.frames = attempt.frames + 1
        record_frame(m)
        if attempt.ghost and not obj_get_first_with_behavior_id(ghost_behavior) then
            spawn_non_sync_object(ghost_behavior, E_MODEL_MARIO, 0, 0, 0, nil)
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
    result = { frames = frames, best = best }
    attempt = nil
end

local function on_death()
    attempt = nil
    result = nil
end

local function on_hud_render()
    if not attempt and not result then return end
    djui_hud_set_resolution(RESOLUTION_N64)
    djui_hud_set_font(FONT_NORMAL)
    djui_hud_set_color(255, 255, 255, 255)
    local text = attempt and ('TIME ' .. time_string(attempt.frames))
        or ('TIME ' .. time_string(result.frames) .. '  BEST ' .. time_string(result.best))
    djui_hud_print_text(text, 8, 28, 0.5)
    if attempt and attempt.ghost then
        local label = attempt.ghost.legacy and 'GHOST IMPORTED' or string.format('GHOST STAR %d', attempt.ghost.star + 1)
        djui_hud_print_text(label, 8, 40, 0.5)
    end
end

hook_event(HOOK_ON_LEVEL_INIT, on_level_init)
hook_event(HOOK_MARIO_UPDATE, mario_update)
hook_event(HOOK_ON_INTERACT, on_interact)
hook_event(HOOK_ON_DEATH, on_death)
hook_event(HOOK_ON_HUD_RENDER, on_hud_render)

hook_chat_command('ghost', '[auto|local|imported] select ghost on next course entry', function(message)
    local source = message:lower():match('^%s*(%a+)%s*$')
    if source ~= 'auto' and source ~= 'local' and source ~= 'imported' then return false end
    mod_storage_save('ghost_source', source)
    djui_chat_message_create('Ghost source: ' .. source .. ' (next course entry)')
    return true
end)
