#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
#include "src/game/mario_misc.c"

struct Object *gCurGraphNodeProcessingObject;
struct GraphNodeObject *gCurGraphNodeObject;
struct Object *gMarioObjects[MAX_PLAYERS];
struct MarioState gMarioStates[MAX_PLAYERS];
struct NetworkPlayer gNetworkPlayers[MAX_PLAYERS];
const BehaviorScript bhvMario[] = { 0 };
static void *allocations[64];
static int allocationCount;
void *alloc_display_list(u32 size) {
    void *p = calloc(1, size);
    assert(p && allocationCount < 64);
    allocations[allocationCount++] = p;
    return p;
}
struct NetworkPlayer *network_player_from_global_index(u8 index) {
    return &gNetworkPlayers[index == 7 ? 1 : 0];
}
enum BehaviorId get_id_from_behavior(const BehaviorScript *behavior) { return (enum BehaviorId)(behavior == NULL ? 0 : behavior[0]); }
const char *get_behavior_name_from_id(enum BehaviorId id) { return id == 123 ? "bhvTimeTrialGhost" : "other"; }
static void reset_allocations(void) {
    for (int i = 0; i < allocationCount; i++) free(allocations[i]);
    allocationCount = 0;
}

static void check_cap_effect(int expected) {
    struct GraphNodeSwitchCase node = {0};
    geo_switch_mario_cap_effect(GEO_CONTEXT_RENDER, (struct GraphNode *)&node, NULL);
    assert(node.selectedCase == expected);
}

static void check_alpha(int expected, int expectedLayer) {
    struct GraphNodeGenerated node = {0};
    Gfx *gfx = geo_mirror_mario_set_alpha(GEO_CONTEXT_RENDER, (struct GraphNode *)&node, NULL);
    assert(gfx);
    assert((node.fnNode.node.flags >> 8) == expectedLayer);
    int envIndex = expected == 255 ? 0 : 1;
    assert(((gfx[envIndex].words.w0 >> 24) & 0xff) == G_SETENVCOLOR);
    assert((gfx[envIndex].words.w1 & 0xff) == expected);
    reset_allocations();
}

static void check_palette_color(int expectedLayer, u8 r, u8 g, u8 b) {
    struct GraphNodeGenerated node = {0};
    assert(geo_mario_set_player_colors(GEO_CONTEXT_RENDER, (struct GraphNode *)&node, NULL));
    assert((node.fnNode.node.flags >> 8) == expectedLayer);
    assert(allocationCount == PLAYER_PART_MAX + 1);
    for (int i = 1; i <= PLAYER_PART_MAX; i++) {
        Lights1 *light = allocations[i];
        assert(light->l[0].l.col[0] == r && light->l[0].l.col[1] == g && light->l[0].l.col[2] == b);
    }
    reset_allocations();
}

static void check_palette(int expectedLayer) { check_palette_color(expectedLayer, 20, 40, 60); }

int main(void) {
    struct Object ghost = {0}, other = {0}, mario = {0};
    const BehaviorScript ghostBehavior[] = {123}, otherBehavior[] = {124};
    ghost.behavior = ghostBehavior;
    other.behavior = otherBehavior;
    mario.behavior = bhvMario;
    mario.oBehParams = 1;
    gMarioObjects[0] = &mario;
    for (int p = 0; p < PLAYER_PART_MAX; p++) {
        gNetworkPlayers[0].overridePalette.parts[p][0] = 20;
        gNetworkPlayers[0].overridePalette.parts[p][1] = 40;
        gNetworkPlayers[0].overridePalette.parts[p][2] = 60;
    }
    gBodyStates[0].shadeR = gBodyStates[0].shadeG = gBodyStates[0].shadeB = 255;
    gBodyStates[0].lightR = gBodyStates[0].lightG = gBodyStates[0].lightB = 255;

    /* Ghost appearance is independent of the local player's cap effect. */
    for (int state = 0; state <= MODEL_STATE_METAL; state += 0x100) {
        gBodyStates[0].modelState = state;
        gCurGraphNodeProcessingObject = &ghost;
        check_cap_effect(1);
        check_alpha(128, LAYER_TRANSPARENT);
        check_palette(LAYER_TRANSPARENT);
        assert(gBodyStates[0].modelState == state);
        assert(gNetworkPlayers[0].overridePalette.parts[0][0] == 20);
    }

    /* A remote player's ghost remains translucent and uses that player's palette. */
    gNetworkPlayers[1].localIndex = 1;
    for (int p = 0; p < PLAYER_PART_MAX; p++) {
        gNetworkPlayers[1].overridePalette.parts[p][0] = 80;
        gNetworkPlayers[1].overridePalette.parts[p][1] = 100;
        gNetworkPlayers[1].overridePalette.parts[p][2] = 120;
    }
    gBodyStates[1].shadeR = gBodyStates[1].shadeG = gBodyStates[1].shadeB = 255;
    gBodyStates[1].lightR = gBodyStates[1].lightG = gBodyStates[1].lightB = 255;
    ghost.globalPlayerIndex = 7;
    gCurGraphNodeProcessingObject = &ghost;
    check_cap_effect(1);
    check_alpha(128, LAYER_TRANSPARENT);
    check_palette_color(LAYER_TRANSPARENT, 80, 100, 120);
    assert(gNetworkPlayers[0].overridePalette.parts[0][0] == 20);
    ghost.globalPlayerIndex = 0;

    /* Developer samples are red and do not alter the owner's saved palette. */
    ghost.oBehParams = 0x10001;
    gCurGraphNodeProcessingObject = &ghost;
    struct PlayerColor previous = gNetworkPlayerColors[0];
    check_alpha(128, LAYER_TRANSPARENT);
    check_palette_color(LAYER_TRANSPARENT, 255, 32, 32);
    assert(memcmp(&previous, &gNetworkPlayerColors[0], sizeof(previous)) == 0);
    assert(gNetworkPlayers[0].overridePalette.parts[0][0] == 20);
    ghost.oBehParams = 1;
    check_palette(LAYER_TRANSPARENT);

    /* Rendering the ghost must not change another object's or Mario's state. */
    gBodyStates[0].modelState = 0;
    gCurGraphNodeProcessingObject = &other;
    check_cap_effect(0);
    check_alpha(255, LAYER_OPAQUE);
    check_palette(LAYER_OPAQUE);
    gCurGraphNodeProcessingObject = &mario;
    check_cap_effect(0);
    check_alpha(255, LAYER_OPAQUE);
    check_palette(LAYER_OPAQUE);
    gBodyStates[0].modelState = MODEL_STATE_METAL;
    check_cap_effect(2);
    check_alpha(255, LAYER_OPAQUE);
    gBodyStates[0].modelState = MODEL_STATE_NOISE_ALPHA;
    check_cap_effect(1);
    check_alpha(128, LAYER_TRANSPARENT);
    check_palette(LAYER_TRANSPARENT);

    /* Mirror Mario follows the real body state, even after rendering a ghost. */
    gBodyStates[0].modelState = MODEL_STATE_METAL;
    gCurGraphNodeProcessingObject = (struct Object *)&gMirrorMario[0];
    gCurGraphNodeObject = &gMirrorMario[0];
    check_cap_effect(2);
    check_alpha(255, LAYER_OPAQUE);
    puts("Ghost appearance tests passed");
    return 0;
}
