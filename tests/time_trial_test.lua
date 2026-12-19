local hooks, saved, hud = {}, {}, ''
local commands = {}
local selectorVisible, selectorTexts, selectorRects = false, {}, 0
local fanfares = 0
function play_race_fanfare() fanfares = fanfares + 1 end
local files, behavior, ghost, objects = {}, nil, nil, {}
local fs = {}
setmetatable(fs, { __index = function(_, key)
    if key == 'numFiles' then local n = 0; for _ in pairs(files) do n = n + 1 end; return n end
end })
function fs:get_filename(index)
    local names = {}; for name in pairs(files) do names[#names + 1] = name end
    table.sort(names); return names[index + 1]
end
local failWrite, failSave = false, false

function fs:get_file(path) return files[path] end
function fs:create_file(path)
    local file = { data = '', size = 0, offset = 0 }
    function file:rewind() self.offset = 0; return true end
    function file:erase() self.data = ''; self.size = 0; return true end
    function file:write_bytes(bytes)
        if failWrite then return false end
        self.data, self.size = bytes, #bytes
        return true
    end
    function file:read_bytes() return self.data end
    files[path] = file
    return file
end
function fs:delete_file(path) files[path] = nil; return true end
function fs:move_file(from, to) files[to], files[from] = files[from], nil; return true end
function fs:save() return not failSave end
function mod_fs_get() return fs end
function mod_fs_create() return fs end

OBJ_LIST_DEFAULT, OBJ_FLAG_UPDATE_GFX_POS_AND_ANGLE = 1, 2
GRAPH_RENDER_INVISIBLE, E_MODEL_MARIO = 4, 1
function hook_behavior(_, _, _, init, loop) behavior = { init = init, loop = loop }; return 1 end
function obj_scale(obj, scale) obj.scale = scale end
function obj_mark_for_deletion(obj)
    obj.deleted = true
    if ghost == obj then ghost = nil; for _, item in ipairs(objects) do if not item.deleted then ghost = item; break end end end
end
function obj_get_first_with_behavior_id(id)
    if id == id_bhvActSelector then return selectorVisible and {} or nil end
    return ghost
end
function obj_get_next_with_same_behavior_id(obj)
    local found = false
    for _, item in ipairs(objects) do
        if found and not item.deleted then return item end
        if item == obj then found = true end
    end
end
function spawn_non_sync_object(_, _, _, _, _, setup)
    local obj = { header = { gfx = { node = { flags = 0 }, animInfo = {} } } }
    if setup then setup(obj) end
    behavior.init(obj)
    objects[#objects + 1] = obj
    if not ghost then ghost = obj end
    return obj
end
function network_send_bytestring_to() end
MAX_PLAYERS = 16
HOOK_UPDATE, HOOK_ON_PACKET_BYTESTRING_RECEIVE = 6, 7
HOOK_ON_RESTART_COURSE = 8
HOOK_ON_ACT_SELECT, id_bhvActSelector = 9, 300
MARIO_ANIM_WALKING = 72
function get_mario_vanilla_animation(id) if id >= 0 and id < 200 then return { id = id, loopStart = 0, loopEnd = 100 } end end
local floorHeight, floorQueries = 64, 0
function find_floor_height()
    floorQueries = floorQueries + 1
    return floorHeight
end
function get_area_update_counter() return 42 end
HOOK_ON_LEVEL_INIT, HOOK_MARIO_UPDATE, HOOK_ON_INTERACT, HOOK_ON_DEATH, HOOK_ON_HUD_RENDER = 1, 2, 3, 4, 5
COURSE_NONE, LEVEL_ENDING, INTERACT_STAR_OR_KEY, id_bhvBowserKey = 0, 99, 12, 2
COURSE_BOB, LEVEL_BOB = 1, 9
RESOLUTION_N64, FONT_NORMAL = 1, 1
ACT_STAR_DANCE_EXIT, ACT_STAR_DANCE_NO_EXIT, ACT_STAR_DANCE_WATER, ACT_FALL_AFTER_STAR_GRAB = 101, 102, 103, 104
gNetworkPlayers = { [0] = { globalIndex = 7, currCourseNum = 0, currLevelNum = 1, currAreaIndex = 1, currActNum = 1 } }
gLevelValues = { useGlobalStarIds = 0, floorLowerLimit = -11000 }
function hook_event(id, callback) hooks[id] = callback end
function hook_chat_command(name, help, callback) commands[name] = callback end
function djui_chat_message_create() end
function mod_storage_load(key) return saved[key] end
function mod_storage_save(key, value) saved[key] = value end
function get_id_from_behavior(behavior) return behavior end
function djui_hud_set_resolution() end
function djui_hud_set_font() end
function djui_hud_set_color() end
local developerHud
function djui_hud_print_text(text, x, y)
    if y == 28 then hud = text elseif y == 52 then developerHud = text end
    selectorTexts[#selectorTexts + 1] = text
end
function djui_hud_render_rect() selectorRects = selectorRects + 1 end

dofile('mods/time-trial.lua')
local localMario = { playerIndex = 0, marioObj = { header = { gfx = {
    pos = { x = 10, y = 20, z = 30 }, angle = { x = 0, y = 300, z = 0 },
    animInfo = { animID = 72, animFrame = 4, animYTrans = 5 }
} } } }
local remoteMario = { playerIndex = 1 }
local star = { behavior = 1, oBehParams = 2 << 24 }
local function enter(course, level)
    gNetworkPlayers[0].currCourseNum, gNetworkPlayers[0].currLevelNum = course, level
    ghost, objects = nil, {} -- level loading clears the old objects
    hooks[HOOK_ON_LEVEL_INIT]()
end
local function tick(count)
    for _ = 1, count do hooks[HOOK_MARIO_UPDATE](localMario) end
end
local function collect(mario, object, interacted)
    hooks[HOOK_ON_INTERACT](mario, object, INTERACT_STAR_OR_KEY, interacted)
end
local function display()
    hud = ''
    hooks[HOOK_ON_HUD_RENDER]()
    return hud
end

enter(1, 1)
tick(30)
collect(remoteMario, star, true)
collect(localMario, star, false)
collect(localMario, { behavior = id_bhvBowserKey, oBehParams = 0 }, true)
assert(display() == 'TIME 0:01.00')
assert(fanfares == 0) -- remote, failed and key interactions don't count
-- A change within a course must not restart the timer.
enter(1, 2)
tick(30)
collect(localMario, star, true)
assert(saved.course_1_star_2 == '60')
localMario.action, localMario.actionTimer = ACT_FALL_AFTER_STAR_GRAB, 0
tick(4)
assert(fanfares == 0) -- wait for the airborne star dance
localMario.action, localMario.actionTimer = ACT_STAR_DANCE_EXIT, 0
tick(1)
assert(fanfares == 0) -- wait until the normal star music starts
localMario.actionTimer = 1
tick(2)
assert(fanfares == 1) -- play the race fanfare exactly once
localMario.action, localMario.actionTimer = nil, nil
assert(files['ghost-1-2.bin'] and files['ghost-1-2.bin'].data:sub(1, 4) == 'TTG1')
assert(display() == 'TIME 0:02.00  BEST 0:02.00')
collect(localMario, star, true)
assert(saved.course_1_star_2 == '60')
-- Restarting the same course starts a new attempt and preserves saved bests.
enter(1, 1)
tick(20)
hooks[HOOK_ON_RESTART_COURSE]()
assert(display() == '' and saved.course_1_star_2 == '60')
enter(1, 1)
tick(10)
collect(localMario, star, true)
assert(display() == 'TIME 0:00.33  BEST 0:00.33')
assert(saved.course_1_star_2 == '10')
tick(1)
assert(fanfares == 2) -- nonstop/other actions play without waiting for a dance
-- Restarting before a pending fanfare does not leak it into the next attempt.
enter(0, 1)
enter(1, 1)
tick(3)
collect(localMario, star, true)
hooks[HOOK_ON_RESTART_COURSE]()
enter(1, 1)
tick(1)
assert(fanfares == 2)
-- Restore the earlier best for the replay checks below.
saved.course_1_star_2 = '60'
files['ghost-1-2.bin'] = nil
enter(0, 1)
enter(1, 1)
tick(60)
collect(localMario, star, true)
enter(0, 1)
enter(1, 1)
tick(1)
assert(ghost and ghost.oIntangibleTimer == -1 and ghost.scale == 1.0 and ghost.globalPlayerIndex == 7)
assert((ghost.header.gfx.node.flags & GRAPH_RENDER_INVISIBLE) ~= 0)
behavior.loop(ghost)
assert((ghost.header.gfx.node.flags & GRAPH_RENDER_INVISIBLE) == 0)
assert(ghost.oPosX == 10 and ghost.oPosY == 20 and ghost.oFaceAngleYaw == 300)
assert(ghost.header.gfx.animInfo.animID == 72 and ghost.header.gfx.animInfo.animFrame == 4)
gNetworkPlayers[0].currAreaIndex = 2
behavior.loop(ghost)
assert((ghost.header.gfx.node.flags & GRAPH_RENDER_INVISIBLE) ~= 0)
gNetworkPlayers[0].currAreaIndex = 1
tick(89)
collect(localMario, star, true)
assert(display() == 'TIME 0:03.00  BEST 0:02.00')
enter(0, 1)
enter(1, 1)
tick(15)
collect(localMario, star, true)
assert(saved.course_1_star_2 == '15')
enter(0, 1)
enter(2, 1)
tick(30)
collect(localMario, star, true)
assert(saved.course_2_star_2 == '30')
enter(0, 1)
enter(1, 1)
tick(10)
hooks[HOOK_ON_DEATH]()
collect(localMario, star, true)
assert(display() == '' and saved.course_1_star_2 == '15')
-- A failed ghost write keeps the previous replay intact even if the time improves.
local oldGhost = files['ghost-1-2.bin'].data
enter(0, 1)
enter(1, 1)
tick(5)
failWrite = true
collect(localMario, star, true)
failWrite = false
assert(saved.course_1_star_2 == '5' and files['ghost-1-2.bin'].data == oldGhost)
-- Truncated files are ignored instead of being unpacked.
files['ghost-1-2.bin'].data = 'TTG1bad'
files['ghost-1-2.bin'].size = 7
enter(0, 1)
enter(1, 1)
tick(1)
assert(ghost == nil)
-- Times from before ghosts existed do not prevent a replay from being created.
saved.course_3_star_2 = '2'
enter(0, 1)
enter(3, 1)
tick(4)
collect(localMario, star, true)
assert(saved.course_3_star_2 == '2' and files['ghost-3-2.bin'])
local firstReplay = files['ghost-3-2.bin'].data
enter(0, 1)
enter(3, 1)
tick(6)
collect(localMario, star, true)
assert(files['ghost-3-2.bin'].data == firstReplay)
enter(0, 1)
enter(3, 1)
tick(3)
collect(localMario, star, true)
assert(files['ghost-3-2.bin'].data ~= firstReplay and saved.course_3_star_2 == '2')
-- Invalid animation frames are hidden, never handed to the renderer.
local file = files['ghost-3-2.bin']
local format = '<fffhhhiiiHH'
file.data = file.data:sub(1, 8) .. string.pack(format, 0, 0, 0, 0, 0, 0, 72, -1, 0, 1, 1) .. file.data:sub(9 + string.packsize(format))
file.size = #file.data
enter(0, 1)
enter(3, 1)
tick(1)
behavior.loop(ghost)
assert((ghost.header.gfx.node.flags & GRAPH_RENDER_INVISIBLE) ~= 0)
-- A selected act uses its matching star even if another star was recorded last.
enter(0, 1)
enter(4, 1)
localMario.marioObj.header.gfx.pos.x = 100
tick(2)
collect(localMario, { behavior = 1, oBehParams = 0 }, true)
enter(0, 1)
enter(4, 1)
localMario.marioObj.header.gfx.pos.x = 200
tick(2)
collect(localMario, { behavior = 1, oBehParams = 1 << 24 }, true)
gNetworkPlayers[0].currActNum = 1
enter(0, 1)
enter(4, 1)
tick(1)
assert(#objects == 2)
behavior.loop(objects[1]); behavior.loop(objects[2])
assert(objects[1].oPosX == 100 and objects[2].oPosX == 200)
hooks[HOOK_ON_DEATH]()
for _, obj in ipairs(objects) do behavior.loop(obj); assert(obj.deleted) end
assert(ghost == nil)
-- Format from the supplied MIPS code: table entries contain level, act,
-- frame count and an absolute RAM pointer; frames are big endian.
local legacyFrame = '>fi2I2fI1I1I2'
local header = string.pack('>I1I1I2I4', 9, 2, 2, 0x80400400)
    .. string.pack('>I1I1I2I4', 9, 3, 1, 0x80400420)
local first = string.pack(legacyFrame, 12.5, -128, 0xFE00, -33.25, 0, 72, 4)
local second = string.pack(legacyFrame, 44, 999, 0x2000, 55, 0, 73, 8)
local third = string.pack(legacyFrame, 777, 1, 1, 1, 0, 72, 1)
local image = header .. string.rep('\0', 0x400 - #header) .. first .. second .. third
local legacy = fs:create_file('legacy-ghosts.bin')
legacy.data, legacy.size = image, #image
assert(commands.ghost('imported'))
gNetworkPlayers[0].currActNum = 2
enter(0, 1)
enter(5, 9)
tick(1)
assert(ghost)
behavior.loop(ghost)
assert(ghost.oPosX == 12.5 and ghost.oPosY == -128 and ghost.oPosZ == -33.25)
assert(ghost.oFaceAngleYaw == -512 and ghost.header.gfx.animInfo.animFrame == 4)
tick(1)
behavior.loop(ghost)
assert(ghost.oPosX == 44 and ghost.oPosY == 999 and ghost.oPosZ == 55)
-- The old format records no area; hide it outside the entry area.
gNetworkPlayers[0].currAreaIndex = 2
behavior.loop(ghost)
assert((ghost.header.gfx.node.flags & GRAPH_RENDER_INVISIBLE) ~= 0)
gNetworkPlayers[0].currAreaIndex = 1
-- Find the next act's table entry rather than playing a different route.
gNetworkPlayers[0].currActNum = 3
enter(0, 1)
enter(5, 9)
tick(1)
behavior.loop(ghost)
assert(ghost.oPosX == 777)
-- A frame with the end marker is never shown.
legacy.data = image:sub(1, 0x400 + 12) .. '\1' .. image:sub(0x400 + 14)
enter(0, 1)
gNetworkPlayers[0].currActNum = 2
enter(5, 9)
tick(1)
behavior.loop(ghost)
assert((ghost.header.gfx.node.flags & GRAPH_RENDER_INVISIBLE) ~= 0)
-- Bad pointers and truncated records are ignored.
local broken = string.pack('>I1I1I2I4', 9, 2, 2, 0x807FFFF0)
    .. image:sub(9)
legacy.data, legacy.size = broken, #broken
enter(0, 1)
enter(5, 9)
tick(1)
assert(ghost == nil)
assert(not commands.ghost('invalid') and saved.ghost_source == 'imported')
-- Auto selects an imported ghost if no local ghost exists for this act.
legacy.data, legacy.size = image, #image
assert(commands.ghost('auto'))
enter(0, 1)
enter(5, 9)
tick(1)
behavior.loop(ghost)
assert(ghost.oPosX == 12.5)
-- A matching local recording takes priority in auto mode.
local localReplay = fs:create_file('ghost-5-1.bin')
localReplay.data = 'TTG1' .. string.pack('<I4', 1)
    .. string.pack('<fffhhhiiiHH', 321, 10, 20, 0, 0, 0, 72, 4, 0, 9, 1)
localReplay.size = #localReplay.data
enter(0, 1)
enter(5, 9)
tick(1)
behavior.loop(ghost)
assert(ghost.oPosX == 321)
assert(commands.ghost('imported'))
enter(0, 1)
enter(5, 9)
tick(1)
behavior.loop(ghost)
assert(ghost.oPosX == 12.5)
assert(commands.ghost('local'))
enter(0, 1)
gNetworkPlayers[0].currActNum = 1
enter(4, 1)
tick(1)
behavior.loop(ghost)
assert(ghost.oPosX == 100)
-- Developer sample appears only for matching course/level/act, alongside
-- personal recordings; its target never replaces saved personal bests.
hooks[HOOK_ON_DEATH]()
gNetworkPlayers[0].currActNum = 1
enter(0, 1)
enter(COURSE_BOB, LEVEL_BOB)
developerHud = nil
tick(1)
hooks[HOOK_ON_HUD_RENDER]()
assert(developerHud == 'SAMPLE DEV 1:10.00')
local sample
for _, obj in ipairs(objects) do
    if (obj.oBehParams & 0x10000) ~= 0 then sample = obj end
end
assert(sample)
behavior.loop(sample)
assert((sample.header.gfx.node.flags & GRAPH_RENDER_INVISIBLE) == 0)
assert(sample.oPosX == -6558 and sample.oPosZ == 6464)
assert(sample.oPosY == 64 and sample.header.gfx.animInfo.animYTrans == 0xBD)
floorHeight = 88
tick(1)
behavior.loop(sample)
assert(sample.oPosY == 88 and sample.header.gfx.animInfo.animFrame > 1)
floorHeight = gLevelValues.floorLowerLimit
behavior.loop(sample)
assert((sample.header.gfx.node.flags & GRAPH_RENDER_INVISIBLE) ~= 0)
floorHeight = -600
behavior.loop(sample)
assert((sample.header.gfx.node.flags & GRAPH_RENDER_INVISIBLE) ~= 0)
floorHeight = 64
tick(328)
behavior.loop(sample)
assert(sample.oPosX == -4200 and sample.oPosZ == 4500)
assert((sample.header.gfx.node.flags & GRAPH_RENDER_INVISIBLE) == 0)
gNetworkPlayers[0].currAreaIndex = 2
local queriesBeforeAreaChange = floorQueries
behavior.loop(sample)
assert((sample.header.gfx.node.flags & GRAPH_RENDER_INVISIBLE) ~= 0)
assert(floorQueries == queriesBeforeAreaChange)
gNetworkPlayers[0].currAreaIndex = 1
collect(localMario, { behavior = 1, oBehParams = 0 }, true)
assert(saved.course_1_star_0 == '330')
developerHud = nil
hooks[HOOK_ON_HUD_RENDER]()
assert(developerHud == 'SAMPLE DEV 1:10.00')
gNetworkPlayers[0].currActNum = 6
enter(0, 1)
enter(COURSE_BOB, LEVEL_BOB)
developerHud = nil
tick(1)
hooks[HOOK_ON_HUD_RENDER]()
assert(developerHud == 'SAMPLE DEV 0:45.00')
gNetworkPlayers[0].currActNum = 2
enter(0, 1)
enter(COURSE_BOB, LEVEL_BOB)
developerHud = nil
tick(1)
hooks[HOOK_ON_HUD_RENDER]()
assert(developerHud == nil)
-- Act select reports the actual selected star, shows saved replay data and
-- sample developer times, and does not leak the panel into gameplay.
local function selector(course, level, index, visible)
    hooks[HOOK_ON_ACT_SELECT](course, level, index, visible)
    selectorTexts, selectorRects = {}, 0
    hooks[HOOK_ON_HUD_RENDER]()
    return table.concat(selectorTexts, '|')
end
selectorVisible = true
local panel = selector(COURSE_BOB, LEVEL_BOB, 0, 6)
assert(panel:find('STAR 1', 1, true) and panel:find('GHOST 0:11.00', 1, true))
assert(panel:find('SAMPLE DEV 1:10.00', 1, true) and selectorRects == 15)
panel = selector(COURSE_BOB, LEVEL_BOB, 5, 6)
assert(panel:find('STAR 6', 1, true) and panel:find('NO SAVED GHOST', 1, true))
assert(panel:find('SAMPLE DEV 0:45.00', 1, true))
panel = selector(COURSE_BOB, LEVEL_BOB, 3, 6)
assert(panel:find('NO SAVED GHOST', 1, true) and panel:find('NO DEV GHOST', 1, true))
panel = selector(COURSE_BOB, LEVEL_BOB, 2, 6)
assert(panel:find('NO SAVED GHOST', 1, true)) -- malformed replay is not advertised
panel = selector(2, 8, 0, 6)
assert(panel:find('NO DEV GHOST', 1, true))
panel = selector(COURSE_BOB, LEVEL_BOB, 6, 6)
assert(selectorRects == 0) -- invalid selection does not draw a panel
selector(COURSE_BOB, LEVEL_BOB, 0, 6)
selectorVisible = false
selectorTexts, selectorRects = {}, 0
hooks[HOOK_ON_HUD_RENDER]()
assert(selectorRects == 0 and not table.concat(selectorTexts, '|'):find('NO DEV GHOST', 1, true))
print('Time Trial and ghost tests passed')
