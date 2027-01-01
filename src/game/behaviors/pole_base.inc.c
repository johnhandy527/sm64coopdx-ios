// pole_base.inc.c

void bhv_pole_base_loop(void) {
    // This is physical separation, so both the local real player and the
    // gameplay clone are eligible. Remote players are handled by their own
    // client, and the push helper still updates each participating state.
    struct MarioState *marioState = nearest_local_interaction_mario_state_to_object(o);
    if (marioState == NULL || marioState->marioObj == NULL) { return; }
    f32 playerY = marioState->marioObj->oPosY;
    if (o->oPosY - 10.0f < playerY && playerY < o->oPosY + o->hitboxHeight + 30.0f) {
        if (o->oTimer > 10) {
            if (!(marioState->action & MARIO_PUNCHING)) {
                cur_obj_push_mario_away(70.0f);
            }
        }
    }
}
