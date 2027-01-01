#include <PR/ultratypes.h>
#include <stdint.h>
#include <stdlib.h>

#include "sm64.h"
#include "debug.h"
#include "interaction.h"
#include "mario.h"
#include "object_list_processor.h"
#include "obj_behaviors.h"
#include "spawn_object.h"
#include "pc/network/network_player.h"
#include "pc/emulator/emu_ghost.h"

struct Object *debug_print_obj_collision(struct Object *a) {
    if (!a) { return NULL; }
    struct Object *sp24;

    s32 count = a->numCollidedObjs > 4 ? 4 : a->numCollidedObjs;
    for (s32 i = 0; i < count; i++) {
        print_debug_top_down_objectinfo("ON", 0);
        sp24 = a->collidedObjs[i];
        if (sp24 != gMarioObject) {
            return sp24;
        }
    }
    return NULL;
}

// Invisible objects can still be tangible. Deactivated objects and objects
// whose intangible timer is armed cannot participate in a new contact.
static bool object_collision_is_tangible(struct Object *obj) {
    return obj != NULL && (obj->activeFlags & ACTIVE_FLAG_ACTIVE) != 0
        && obj->oIntangibleTimer == 0;
}

// Player/object contacts which do not fit in Object's legacy four-pointer
// array are kept in a frame-local overflow list. The Object layout is left
// unchanged for save states, Lua bindings, and existing behavior code.
struct ObjectCollisionOverflowPair {
    struct Object *a;
    struct Object *b;
};

static struct ObjectCollisionOverflowPair *sObjectCollisionOverflow;
static s32 sObjectCollisionOverflowCount;
static s32 sObjectCollisionOverflowCapacity;
static struct Object *sGhostCollisionObject;

static s32 object_collision_legacy_count(struct Object *obj) {
    if (obj == NULL || obj->numCollidedObjs <= 0 || obj->numCollidedObjs > 4) {
        // Values above the legacy capacity are sentinels/invalid state (the
        // Heave Ho throw uses 20), not permission to scan stale pointers.
        return 0;
    }
    return obj->numCollidedObjs;
}

static bool object_collision_legacy_contains(struct Object *obj, struct Object *other) {
    s32 count = object_collision_legacy_count(obj);
    for (s32 i = 0; i < count; i++) {
        if (obj->collidedObjs[i] == other) { return true; }
    }
    return false;
}

static bool object_collision_overflow_contains(struct Object *a, struct Object *b) {
    for (s32 i = 0; i < sObjectCollisionOverflowCount; i++) {
        struct ObjectCollisionOverflowPair *pair = &sObjectCollisionOverflow[i];
        if ((pair->a == a && pair->b == b) || (pair->a == b && pair->b == a)) {
            return true;
        }
    }
    return false;
}

static bool object_collision_append_overflow(struct Object *a, struct Object *b) {
    if (sObjectCollisionOverflowCount == sObjectCollisionOverflowCapacity) {
        s32 capacity = sObjectCollisionOverflowCapacity == 0 ? 16 : sObjectCollisionOverflowCapacity * 2;
        struct ObjectCollisionOverflowPair *pairs = realloc(
            sObjectCollisionOverflow, (size_t) capacity * sizeof(*pairs));
        if (pairs == NULL) { return false; }
        sObjectCollisionOverflow = pairs;
        sObjectCollisionOverflowCapacity = capacity;
    }
    sObjectCollisionOverflow[sObjectCollisionOverflowCount].a = a;
    sObjectCollisionOverflow[sObjectCollisionOverflowCount].b = b;
    sObjectCollisionOverflowCount++;
    return true;
}

// A pair can be visited from more than one list/pass during the clone pass.
// Check both directions so insertion remains idempotent even if a previous
// pass recorded only one side of the pair.
static bool object_collision_pair_recorded(struct Object *a, struct Object *b) {
    return object_collision_legacy_contains(a, b) || object_collision_legacy_contains(b, a);
}

static bool record_object_collision(struct Object *a, struct Object *b) {
    if (a == NULL || b == NULL || a == b) { return false; }
    if (a->numCollidedObjs < 0 || b->numCollidedObjs < 0
            || a->numCollidedObjs > 4 || b->numCollidedObjs > 4) {
        // Preserve the original full/invalid-array behavior. In particular,
        // heave_ho_act_3() writes 20 as a collision suppression sentinel;
        // never turn that into an overflow contact or index past four slots.
        return false;
    }
    if (object_collision_pair_recorded(a, b) || object_collision_overflow_contains(a, b)) {
        return false;
    }

    bool legacyFull = a->numCollidedObjs >= 4 || b->numCollidedObjs >= 4;
    bool playerPair = (a->oInteractType & INTERACT_PLAYER) != 0
        || (b->oInteractType & INTERACT_PLAYER) != 0;
    if (!legacyFull) {
        a->collidedObjs[a->numCollidedObjs++] = b;
        b->collidedObjs[b->numCollidedObjs++] = a;
    } else {
        // Non-player/object collisions retain the original four-entry limit.
        // Every player/object overlap is important to interaction dispatch, so
        // keep those contacts in the overflow list instead of dropping them.
        if (!playerPair || !object_collision_append_overflow(a, b)) { return false; }
    }

    a->collidedObjInteractTypes |= b->oInteractType;
    b->collidedObjInteractTypes |= a->oInteractType;
    return true;
}

s32 object_collision_has_contact(struct Object *a, struct Object *b) {
    if (a == NULL || b == NULL || a == b) { return FALSE; }
    return object_collision_pair_recorded(a, b) || object_collision_overflow_contains(a, b)
        ? TRUE : FALSE;
}

struct ObjectCollisionContactIterator {
    struct Object *object;
    s32 legacyIndex;
    s32 overflowIndex;
};

static void object_collision_iterator_init(struct ObjectCollisionContactIterator *iterator,
                                           struct Object *object) {
    iterator->object = object;
    iterator->legacyIndex = 0;
    iterator->overflowIndex = 0;
}

static struct Object *object_collision_iterator_next(struct ObjectCollisionContactIterator *iterator) {
    struct Object *object = iterator->object;
    if (object == NULL) { return NULL; }
    s32 legacyCount = object_collision_legacy_count(object);

    while (iterator->legacyIndex < legacyCount) {
        struct Object *other = object->collidedObjs[iterator->legacyIndex++];
        if (other == NULL || other == object) { continue; }
        bool duplicate = false;
        for (s32 j = 0; j + 1 < iterator->legacyIndex; j++) {
            if (object->collidedObjs[j] == other) { duplicate = true; break; }
        }
        if (!duplicate) { return other; }
    }

    while (iterator->overflowIndex < sObjectCollisionOverflowCount) {
        s32 pairIndex = iterator->overflowIndex++;
        struct ObjectCollisionOverflowPair *pair = &sObjectCollisionOverflow[pairIndex];
        if (pair->a != object && pair->b != object) { continue; }
        struct Object *other = pair->a == object ? pair->b : pair->a;
        if (other == NULL || other == object || object_collision_legacy_contains(object, other)) {
            continue;
        }

        bool duplicate = false;
        for (s32 j = 0; j < pairIndex; j++) {
            struct ObjectCollisionOverflowPair *previous = &sObjectCollisionOverflow[j];
            if ((previous->a == object && previous->b == other)
                    || (previous->b == object && previous->a == other)) {
                duplicate = true;
                break;
            }
        }
        if (!duplicate) { return other; }
    }
    return NULL;
}

s32 object_collision_contact_count(struct Object *obj) {
    struct ObjectCollisionContactIterator iterator;
    object_collision_iterator_init(&iterator, obj);
    s32 count = 0;
    while (object_collision_iterator_next(&iterator) != NULL) { count++; }
    return count;
}

struct Object *object_collision_contact_at(struct Object *obj, s32 index) {
    if (index < 0) { return NULL; }
    struct ObjectCollisionContactIterator iterator;
    object_collision_iterator_init(&iterator, obj);
    for (s32 i = 0; i <= index; i++) {
        struct Object *other = object_collision_iterator_next(&iterator);
        if (other == NULL) { return NULL; }
        if (i == index) { return other; }
    }
    return NULL;
}

int detect_player_hitbox_overlap(struct MarioState* local, struct MarioState* remote, f32 scale) {
    if (!local || !remote) { return FALSE; }
    if (!object_collision_is_tangible(local->marioObj)
            || !object_collision_is_tangible(remote->marioObj)) { return FALSE; }
    if (local->marioBodyState == NULL || remote->marioBodyState == NULL) { return FALSE; }
    if (local->marioBodyState->mirrorMario) { return FALSE; }
    if (remote->marioBodyState->mirrorMario) { return FALSE; }

    struct Object* a = local->marioObj;
    f32* aTorso = local->marioBodyState->torsoPos;

    struct Object* b = remote->marioObj;
    f32* bTorso = remote->marioBodyState->torsoPos;

    f32 sp3C = aTorso[1] - a->hitboxDownOffset;
    f32 sp38 = bTorso[1] - b->hitboxDownOffset;
    f32 dx = aTorso[0] - bTorso[0];
    f32 dz = aTorso[2] - bTorso[2];
    f32 collisionRadius = (a->hitboxRadius + b->hitboxRadius) * 1.75f; // slightly increased from 1.5f for the sake of it
    f32 distance = sqrtf(dx * dx + dz * dz);

    if (collisionRadius * scale > distance) {
        f32 sp20 = a->hitboxHeight + sp3C;
        f32 sp1C = b->hitboxHeight + sp38;

        if (sp3C > sp1C) {
            return FALSE;
        }
        if (sp20 < sp38) {
            return FALSE;
        }

        return TRUE;
    }

    return FALSE;
}

static s32 detect_object_hitbox_overlap_impl(struct Object *a, struct Object *b,
                                             bool allowPlayerPair) {
    if (!object_collision_is_tangible(a) || !object_collision_is_tangible(b)) { return 0; }
    f32 sp3C = a->oPosY - a->hitboxDownOffset;
    f32 sp38 = b->oPosY - b->hitboxDownOffset;
    f32 dx = a->oPosX - b->oPosX;
    f32 dz = a->oPosZ - b->oPosZ;
    f32 collisionRadius = a->hitboxRadius + b->hitboxRadius;
    f32 distance = sqrtf(dx * dx + dz * dz);

    // Ordinary player pairs are recorded by check_player_object_collision(),
    // which owns PvP overlap handling. The clone's dedicated player-list pass
    // can explicitly allow a non-Mario object with the player flag; known
    // MarioState pairs still use the dedicated path and are not duplicated.
    if (!allowPlayerPair
            && (a->oInteractType & INTERACT_PLAYER) && (b->oInteractType & INTERACT_PLAYER)) {
        return 0;
    }

    if (collisionRadius > distance) {
        f32 sp20 = a->hitboxHeight + sp3C;
        f32 sp1C = b->hitboxHeight + sp38;

        if (sp3C > sp1C) {
            return 0;
        }
        if (sp20 < sp38) {
            return 0;
        }
        return record_object_collision(a, b) ? 1 : 0;
    }

    return 0;
}

s32 detect_object_hitbox_overlap(struct Object *a, struct Object *b) {
    return detect_object_hitbox_overlap_impl(a, b, false);
}

s32 detect_object_hurtbox_overlap(struct Object *a, struct Object *b) {
    if (!a || !b) { return 0; }

    f32 sp3C = a->oPosY - a->hitboxDownOffset;
    f32 sp38 = b->oPosY - b->hitboxDownOffset;
    f32 sp34 = a->oPosX - b->oPosX;
    f32 sp2C = a->oPosZ - b->oPosZ;
    f32 sp28 = a->hurtboxRadius + b->hurtboxRadius;
    f32 sp24 = sqrtf(sp34 * sp34 + sp2C * sp2C);

    if ((a->oInteractType & INTERACT_PLAYER) && a->oBehParams == 1) {
        b->oInteractionSubtype |= INT_SUBTYPE_DELAY_INVINCIBILITY;
    }

    if (sp28 > sp24) {
        f32 sp20 = a->hitboxHeight + sp3C;
        f32 sp1C = b->hurtboxHeight + sp38;

        if (sp3C > sp1C) {
            return 0;
        }
        if (sp20 < sp38) {
            return 0;
        }
        if ((a->oInteractType & INTERACT_PLAYER) && a->oBehParams == 1) {
            b->oInteractionSubtype &= ~INT_SUBTYPE_DELAY_INVINCIBILITY;
        }
        return 1;
    }

    return 0;
}

static bool object_collision_contact_is_active(struct Object *contact) {
    if (contact == NULL) { return false; }
    uintptr_t address = (uintptr_t) contact;
    uintptr_t base = (uintptr_t) gObjectPool;
    uintptr_t end = base + OBJECT_POOL_CAPACITY * sizeof(struct Object);
    if (address < base || address >= end || ((address - base) % sizeof(struct Object)) != 0) {
        return false;
    }
    return (contact->activeFlags & ACTIVE_FLAG_ACTIVE) != 0;
}

// Object pool slots can be reused after unload. Remove the old slot from every
// collision record before cleanup leaves a dangling contact behind. The mask is
// rebuilt only for lists which actually contained the removed object.
void remove_object_collision_references(struct Object *removed) {
    if (removed == NULL) { return; }
    if (removed == sGhostCollisionObject) { sGhostCollisionObject = NULL; }

    // Overflow pairs have the same lifetime as the legacy arrays. Remove the
    // unloaded slot immediately, and discard any pool slot which has already
    // become inactive so a reused slot cannot inherit an old contact.
    s32 overflowOut = 0;
    for (s32 i = 0; i < sObjectCollisionOverflowCount; i++) {
        struct ObjectCollisionOverflowPair pair = sObjectCollisionOverflow[i];
        bool stale = pair.a == removed || pair.b == removed;
        if (!stale) {
            uintptr_t addresses[2] = { (uintptr_t) pair.a, (uintptr_t) pair.b };
            uintptr_t base = (uintptr_t) gObjectPool;
            uintptr_t end = base + OBJECT_POOL_CAPACITY * sizeof(struct Object);
            for (s32 j = 0; j < 2; j++) {
                if (addresses[j] >= base && addresses[j] < end
                        && ((addresses[j] - base) % sizeof(struct Object)) == 0) {
                    struct Object *contact = (struct Object *) addresses[j];
                    if ((contact->activeFlags & ACTIVE_FLAG_ACTIVE) == 0) { stale = true; }
                }
            }
        }
        if (!stale) { sObjectCollisionOverflow[overflowOut++] = pair; }
    }
    sObjectCollisionOverflowCount = overflowOut;

    for (s32 i = 0; i < OBJECT_POOL_CAPACITY; i++) {
        struct Object *other = &gObjectPool[i];
        if (other != removed && (other->activeFlags & ACTIVE_FLAG_ACTIVE) == 0) {
            continue;
        }
        s32 count = other->numCollidedObjs;
        if (count < 0) { count = 0; }
        if (count > 4) { count = 4; }
        if (other == removed) {
            other->numCollidedObjs = 0;
            other->collidedObjInteractTypes = 0;
            for (s32 j = 0; j < 4; j++) { other->collidedObjs[j] = NULL; }
            continue;
        }

        s32 found = FALSE;
        for (s32 j = 0; j < count; j++) {
            if (other->collidedObjs[j] == removed) { found = TRUE; break; }
        }
        if (!found) { continue; }

        s32 out = 0;
        for (s32 j = 0; j < count; j++) {
            struct Object *contact = other->collidedObjs[j];
            if (contact == removed || !object_collision_contact_is_active(contact)) { continue; }
            other->collidedObjs[out++] = contact;
        }
        for (s32 j = out; j < 4; j++) { other->collidedObjs[j] = NULL; }
        other->numCollidedObjs = out;
        other->collidedObjInteractTypes = 0;
        for (s32 j = 0; j < out; j++) {
            if (object_collision_contact_is_active(other->collidedObjs[j])) {
                other->collidedObjInteractTypes |= other->collidedObjs[j]->oInteractType;
            }
        }
    }
}

static void clear_legacy_contact_record(struct Object *obj) {
    if (obj == NULL) { return; }
    obj->numCollidedObjs = 0;
    obj->collidedObjInteractTypes = 0;
    for (s32 i = 0; i < 4; i++) { obj->collidedObjs[i] = NULL; }
}

// Remove only the supplied participant from a legacy contact array. Other
// contacts in extension lists belong to their original owners and must survive
// the clone's per-frame rebuild.
static void remove_legacy_contact(struct Object *obj, struct Object *removed) {
    if (obj == NULL || removed == NULL || obj->numCollidedObjs <= 0) { return; }
    s32 count = obj->numCollidedObjs > 4 ? 4 : obj->numCollidedObjs;
    bool found = false;
    for (s32 i = 0; i < count; i++) {
        if (obj->collidedObjs[i] == removed) {
            found = true;
            break;
        }
    }
    // This cleanup is selective. Do not rewrite an unrelated object's count,
    // mask, or invalid sentinel merely because it shares a list with the clone.
    if (!found) { return; }

    s32 out = 0;
    for (s32 i = 0; i < count; i++) {
        struct Object *contact = obj->collidedObjs[i];
        if (contact != NULL && contact != removed) {
            obj->collidedObjs[out++] = contact;
        }
    }
    for (s32 i = out; i < 4; i++) { obj->collidedObjs[i] = NULL; }
    obj->numCollidedObjs = out;
    obj->collidedObjInteractTypes = 0;
    for (s32 i = 0; i < out; i++) {
        obj->collidedObjInteractTypes |= obj->collidedObjs[i]->oInteractType;
    }
}

// Remove a replay participant without clearing unrelated contacts in lists
// which the ordinary player pass does not use. Both the object pool and the
// lists are covered so this also works during object creation/destruction.
static void remove_clone_collision_contacts(struct Object *removed) {
    if (removed == NULL) { return; }

    s32 overflowOut = 0;
    for (s32 i = 0; i < sObjectCollisionOverflowCount; i++) {
        struct ObjectCollisionOverflowPair pair = sObjectCollisionOverflow[i];
        if (pair.a != removed && pair.b != removed) {
            sObjectCollisionOverflow[overflowOut++] = pair;
        }
    }
    sObjectCollisionOverflowCount = overflowOut;

    for (s32 listIndex = 0; listIndex < NUM_OBJ_LISTS; listIndex++) {
        struct Object *head = (struct Object *) &gObjectLists[listIndex];
        struct Object *obj = (struct Object *) head->header.next;
        while (obj != NULL && obj != head) {
            if (obj == removed) {
                clear_legacy_contact_record(obj);
            } else {
                remove_legacy_contact(obj, removed);
            }
            if (obj == (struct Object *) obj->header.next) { break; }
            obj = (struct Object *) obj->header.next;
        }
    }

    // Objects which have not been linked into a list yet still need their
    // references invalidated. Reprocessing linked objects is idempotent.
    for (s32 i = 0; i < OBJECT_POOL_CAPACITY; i++) {
        struct Object *obj = &gObjectPool[i];
        if (obj == removed) {
            clear_legacy_contact_record(obj);
        } else {
            remove_legacy_contact(obj, removed);
        }
    }
}

void clear_object_collision(struct Object *a) {
    if (!a) { return; }
    struct Object *sp4 = (struct Object *) a->header.next;

    while (sp4 && sp4 != a) {
        sp4->numCollidedObjs = 0;
        sp4->collidedObjInteractTypes = 0;
        if (sp4->oIntangibleTimer > 0) {
            sp4->oIntangibleTimer--;
        }
        if (sp4 == (struct Object *)sp4->header.next) { break; }
        sp4 = (struct Object *) sp4->header.next;
    }
}

static void check_clone_collision_pair(struct Object *a, struct Object *b, bool allowPlayerPair) {
    if (!object_collision_is_tangible(a) || !object_collision_is_tangible(b) || a == b) { return; }

    // A hurtbox-only object must not become a contact merely because the
    // clone's hitbox overlaps its zero-radius hitbox. Use its hurtbox as the
    // sole overlap test, then record the pair for private interaction dispatch.
    if (b->hitboxRadius == 0.0f && b->hurtboxRadius > 0.0f) {
        if (detect_object_hurtbox_overlap(a, b)) { record_object_collision(a, b); }
        return;
    }

    bool hitboxOverlap = detect_object_hitbox_overlap_impl(a, b, allowPlayerPair) != 0;
    if (hitboxOverlap && b->hurtboxRadius != 0.0f) {
        detect_object_hurtbox_overlap(a, b);
    }
}

static void check_collision_in_list_impl(struct Object *a, struct Object *b, struct Object *c,
                                         bool allowPlayerPair, bool gameplayClone) {
    if (!object_collision_is_tangible(a)) { return; }
    while (b && b != c) {
        if (gameplayClone) {
            check_clone_collision_pair(a, b, allowPlayerPair);
        } else if (object_collision_is_tangible(b)) {
            if (detect_object_hitbox_overlap(a, b) && b->hurtboxRadius != 0.0f) {
                detect_object_hurtbox_overlap(a, b);
            }
        }
        if (b == (struct Object *)b->header.next) { break; }
        b = (struct Object *) b->header.next;
    }
}

void check_collision_in_list(struct Object *a, struct Object *b, struct Object *c) {
    check_collision_in_list_impl(a, b, c, false, false);
}

static bool object_is_mario_state_object(struct Object *obj) {
    if (obj == NULL) { return false; }
    extern struct MarioState gMarioStates[];
    for (s32 i = 0; i < MAX_PLAYERS; i++) {
        if (gMarioStates[i].marioObj == obj) { return true; }
    }
    return false;
}

static bool object_is_owned_gameplay_clone(struct Object *obj) {
    if (obj == NULL) { return false; }
    if (obj == emu_ghost_gameplay_object()) { return true; }
    extern struct MarioState gMarioStates[];
    // The state alias can outlive the active playback pointer during teardown
    // or a restore. Check every private slot, never a fixed player index.
    for (s32 i = 1; i < MAX_PLAYERS; i++) {
        struct MarioState *cloneState = &gMarioStates[i];
        if (cloneState->marioObj == obj && emu_ghost_state_is_clone(cloneState)) {
            return true;
        }
    }
    return false;
}

static void check_clone_player_list_collision(struct Object *gameplayGhost) {
    struct Object *playerList = (struct Object *) &gObjectLists[OBJ_LIST_PLAYER];
    struct Object *player = (struct Object *) playerList->header.next;
    while (player && player != playerList) {
        if (!object_is_owned_gameplay_clone(player) && !object_is_mario_state_object(player)) {
            // Unknown/player-flagged mod objects are physical contacts, not
            // PvP participants. Known MarioStates are handled below with their
            // dedicated torso/ownership semantics. Test this object once;
            // it is not a sublist beginning at the current player.
            check_clone_collision_pair(gameplayGhost, player, true);
        }
        if (player == (struct Object *) player->header.next) { break; }
        player = (struct Object *) player->header.next;
    }
}

static void record_player_hitbox_overlap(struct MarioState *a, struct MarioState *b) {
    if (!is_player_active(a) || !is_player_active(b)) { return; }
    if (!a->visibleToObjects || !b->visibleToObjects) { return; }
    if (!detect_player_hitbox_overlap(a, b, 1.0f)) { return; }

    record_object_collision(a->marioObj, b->marioObj);
}

void check_player_object_collision(void) {
    struct MarioState *gameplayGhostState = emu_ghost_gameplay_state();
    struct Object *gameplayGhost = emu_ghost_gameplay_object();
    bool gameplayGhostReady = gameplayGhost != NULL && gameplayGhostState != NULL
        && gameplayGhostState->visibleToObjects && is_player_active(gameplayGhostState);
    struct Object *playerList = (struct Object *) &gObjectLists[OBJ_LIST_PLAYER];
    struct Object *player = (struct Object *) playerList->header.next;

    while (player && player != playerList) {
        // A clone object can exist before its first frame sync or after death,
        // while it is still linked in the player list. It is not a real player
        // and must not run the ordinary player/world collision path. Check the
        // owned state alias too, since the active pointer may already be NULL.
        bool playerIsClone = object_is_owned_gameplay_clone(player);
        if (player->activeFlags == ACTIVE_FLAG_DEACTIVATED
                || (playerIsClone && !gameplayGhostReady)) {
            player = (struct Object *) player->header.next;
            continue;
        }

        // Keep the original player-list pass. detect_object_hitbox_overlap()
        // excludes player/player pairs; the dedicated state pass below owns
        // those records when the gameplay clone is present.
        check_collision_in_list(player, (struct Object *) player->header.next, playerList);
        if (!playerIsClone) {
            check_collision_in_list(player, (struct Object *) gObjectLists[OBJ_LIST_POLELIKE].next,
                          (struct Object *) &gObjectLists[OBJ_LIST_POLELIKE]);
            check_collision_in_list(player, (struct Object *) gObjectLists[OBJ_LIST_LEVEL].next,
                          (struct Object *) &gObjectLists[OBJ_LIST_LEVEL]);
            check_collision_in_list(player, (struct Object *) gObjectLists[OBJ_LIST_GENACTOR].next,
                          (struct Object *) &gObjectLists[OBJ_LIST_GENACTOR]);
            check_collision_in_list(player, (struct Object *) gObjectLists[OBJ_LIST_PUSHABLE].next,
                          (struct Object *) &gObjectLists[OBJ_LIST_PUSHABLE]);
            check_collision_in_list(player, (struct Object *) gObjectLists[OBJ_LIST_SURFACE].next,
                          (struct Object *) &gObjectLists[OBJ_LIST_SURFACE]);
            check_collision_in_list(player, (struct Object *) gObjectLists[OBJ_LIST_DESTRUCTIVE].next,
                          (struct Object *) &gObjectLists[OBJ_LIST_DESTRUCTIVE]);
        }
        player = (struct Object *) player->header.next;
    }

    if (gameplayGhostReady) {
        check_clone_player_list_collision(gameplayGhost);
        for (s32 listIndex = 0; listIndex < NUM_OBJ_LISTS; listIndex++) {
            if (listIndex == OBJ_LIST_PLAYER) { continue; }
            check_collision_in_list_impl(gameplayGhost, (struct Object *) gObjectLists[listIndex].next,
                                         (struct Object *) &gObjectLists[listIndex], false, true);
        }
    }

    extern struct MarioState gMarioStates[];

    // Preserve the engine's original local-player/remote-player pairing. Do
    // not synthesize remote/remote contacts on every client just because a
    // gameplay clone is present; each network participant owns those exchanges.
    for (s32 i = 1; i < MAX_PLAYERS; i++) {
        if (emu_ghost_state_is_clone(&gMarioStates[i])) { continue; }
        record_player_hitbox_overlap(&gMarioStates[0], &gMarioStates[i]);
    }

    // Add clone/local and clone/remote pairs exactly once. Clone-owned state is
    // excluded even before its object becomes targetable.
    if (gameplayGhostState != NULL) {
        for (s32 i = 0; i < MAX_PLAYERS; i++) {
            if (emu_ghost_state_is_clone(&gMarioStates[i])
                    || &gMarioStates[i] == gameplayGhostState) {
                continue;
            }
            record_player_hitbox_overlap(gameplayGhostState, &gMarioStates[i]);
        }
    }
}

void check_pushable_object_collision(void) {
    struct Object *sp1C = (struct Object *) &gObjectLists[OBJ_LIST_PUSHABLE];
    struct Object *sp18 = (struct Object *) sp1C->header.next;

    while (sp18 && sp18 != sp1C) {
        check_collision_in_list(sp18, (struct Object *) sp18->header.next, sp1C);
        if (sp18 == (struct Object *)sp18->header.next) { break; }
        sp18 = (struct Object *) sp18->header.next;
    }
}

void check_destructive_object_collision(void) {
    struct Object *sp1C = (struct Object *) &gObjectLists[OBJ_LIST_DESTRUCTIVE];
    struct Object *sp18 = (struct Object *) sp1C->header.next;

    while (sp18 && sp18 != sp1C) {
        if (sp18->oDistanceToMario < 2000.0f && !(sp18->activeFlags & ACTIVE_FLAG_UNK9)) {
            check_collision_in_list(sp18, (struct Object *) sp18->header.next, sp1C);
            check_collision_in_list(sp18, (struct Object *) gObjectLists[OBJ_LIST_GENACTOR].next,
                          (struct Object *) &gObjectLists[OBJ_LIST_GENACTOR]);
            check_collision_in_list(sp18, (struct Object *) gObjectLists[OBJ_LIST_PUSHABLE].next,
                          (struct Object *) &gObjectLists[OBJ_LIST_PUSHABLE]);
            check_collision_in_list(sp18, (struct Object *) gObjectLists[OBJ_LIST_SURFACE].next,
                          (struct Object *) &gObjectLists[OBJ_LIST_SURFACE]);
        }
        if (sp18 == (struct Object *)sp18->header.next) { break; }
        sp18 = (struct Object *) sp18->header.next;
    }
}

void detect_object_collisions(void) {
    // Overflow contacts are rebuilt with the legacy arrays every frame. Keep
    // the allocation for reuse, but never expose pairs from the prior frame.
    sObjectCollisionOverflowCount = 0;

    struct Object *currentGhost = emu_ghost_gameplay_object();
    struct MarioState *currentGhostState = emu_ghost_gameplay_state();
    bool cloneReady = currentGhost != NULL && currentGhostState != NULL
        && currentGhostState->visibleToObjects && is_player_active(currentGhostState);

    // Remove only replay-owned records. In particular, do not clear default,
    // extension, spawner, or unimportant lists wholesale: those lists can also
    // contain contacts owned by real players, mods, or other object systems.
    if (sGhostCollisionObject != NULL && sGhostCollisionObject != currentGhost) {
        remove_clone_collision_contacts(sGhostCollisionObject);
        sGhostCollisionObject = NULL;
    }
    if (cloneReady) {
        sGhostCollisionObject = currentGhost;
        remove_clone_collision_contacts(currentGhost);
    } else if (sGhostCollisionObject != NULL) {
        remove_clone_collision_contacts(sGhostCollisionObject);
        sGhostCollisionObject = NULL;
    }

    // These are the lists cleared by the original player collision pass. Keep
    // its intangible-timer behavior unchanged.
    clear_object_collision((struct Object *) &gObjectLists[OBJ_LIST_POLELIKE]);
    clear_object_collision((struct Object *) &gObjectLists[OBJ_LIST_PLAYER]);
    clear_object_collision((struct Object *) &gObjectLists[OBJ_LIST_PUSHABLE]);
    clear_object_collision((struct Object *) &gObjectLists[OBJ_LIST_GENACTOR]);
    clear_object_collision((struct Object *) &gObjectLists[OBJ_LIST_LEVEL]);
    clear_object_collision((struct Object *) &gObjectLists[OBJ_LIST_SURFACE]);
    clear_object_collision((struct Object *) &gObjectLists[OBJ_LIST_DESTRUCTIVE]);
    check_player_object_collision();
    check_destructive_object_collision();
    check_pushable_object_collision();
}
