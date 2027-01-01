// shock_wave.c.inc

f32 D_8032F420[] = { 1.9f, 2.4f, 4.0f, 4.8f };

void bhv_bowser_shock_wave_loop(void) {
    f32 sp2C, sp28, sp24, sp20;
    s16 sp1E = 70;
    o->oBowserShockWaveUnkF4 = o->oTimer * 10;
    cur_obj_scale(o->oBowserShockWaveUnkF4);
    if (gGlobalTimer % 3)
        o->oOpacity -= 1;
    if (o->oTimer > sp1E)
        o->oOpacity -= 5;
    if (o->oOpacity <= 0)
        obj_mark_for_deletion(o);
    if (o->oTimer < sp1E) {
        sp2C = o->oBowserShockWaveUnkF4 * D_8032F420[0];
        sp28 = o->oBowserShockWaveUnkF4 * D_8032F420[1];
        sp24 = o->oBowserShockWaveUnkF4 * D_8032F420[2];
        sp20 = o->oBowserShockWaveUnkF4 * D_8032F420[3];

        // Apply the wave to each local gameplay participant independently.
        // In particular, a clone touching the ring must not write to slot 0,
        // and the real player must not be hit because the clone is nearby.
        for (s32 i = 0; i < MAX_PLAYERS; i++) {
            struct MarioState *marioState = &gMarioStates[i];
            if (!is_player_active(marioState) || marioState->marioObj == NULL) { continue; }
            if (!mario_is_local_player(marioState)
                    && !emu_ghost_is_gameplay_state(marioState)) { continue; }
            if (mario_is_in_air_action(marioState)) { continue; }

            f32 distance = dist_between_objects(o, marioState->marioObj);
            if ((sp2C < distance && distance < sp28)
                || (sp24 < distance && distance < sp20)) {
                marioState->marioObj->oInteractStatus |= INT_STATUS_HIT_BY_SHOCKWAVE;
            }
        }
    }
}
