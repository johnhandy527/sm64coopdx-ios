
struct ObjectHitbox sRecoveryHeartHitbox = {
    .interactType = 0,
    .downOffset = 0,
    .damageOrCoinValue = 0,
    .health = 0,
    .numLootCoins = 0,
    .radius = 50,
    .height = 50,
    .hurtboxRadius = 50,
    .hurtboxHeight = 50,
};

void bhv_recovery_heart_loop(void) {
    obj_set_hitbox(o, &sRecoveryHeartHitbox);

    // Hearts have no interaction type, so interactObj cannot identify the
    // recipient. The local real player owns the shared presentation; the
    // gameplay clone gets an independent private spin and healing accumulator.
    // In particular, never use nearest_interacting_mario_state_to_object():
    // its slot-0 fallback can heal the wrong player after a remote contact.
    struct MarioState *realHeartMario = nearest_local_real_colliding_mario_state_to_object(o);
    struct MarioState *cloneHeartMario = nearest_gameplay_clone_colliding_to_object(o);
    s32 cloneAngleVel = cloneHeartMario != NULL
        ? (s32)(200.0f * cloneHeartMario->forwardVel) + 1000 : 0;
    s32 cloneHeal = emu_ghost_heart_spin_update(
        o, cloneHeartMario, cloneHeartMario != NULL, cloneAngleVel);
    if (cloneHeartMario != NULL && cloneHeal != 0) {
        cloneHeartMario->healCounter += cloneHeal;
    }

    if (realHeartMario != NULL) {
        if (o->oSpinningHeartPlayedSound == 0) {
            cur_obj_play_sound_2(SOUND_GENERAL_HEART_SPIN);
            o->oSpinningHeartPlayedSound += 1;
        }
        o->oAngleVelYaw = (s32)(200.0f * realHeartMario->forwardVel) + 1000;
    } else if (cloneHeartMario == NULL) {
        // Remote-only contact is owned by that player's client. With no local
        // participant, let the shared heart idle down without playing sound.
        // A clone-only contact is deliberately excluded from this shared
        // presentation as well; its spin lives in the private heart table.
        o->oSpinningHeartPlayedSound = 0;
        if ((o->oAngleVelYaw -= 50) < 400) {
            o->oAngleVelYaw = 400;
            o->oSpinningHeartTotalSpin = 0;
        }
    }

    // Do not advance the shared heart's rotation or total-spin accumulator
    // for clone-only contact. The real-player path retains the original
    // presentation and healing; the clone path has already been serviced by
    // emu_ghost_heart_spin_update() above.
    if (realHeartMario != NULL || cloneHeartMario == NULL) {
        if ((o->oSpinningHeartTotalSpin += o->oAngleVelYaw) >= 0x10000) {
            if (realHeartMario != NULL) {
                realHeartMario->healCounter += 4;
            }
            o->oSpinningHeartTotalSpin -= 0x10000;
        }

        o->oFaceAngleYaw += o->oAngleVelYaw;
    }
}
