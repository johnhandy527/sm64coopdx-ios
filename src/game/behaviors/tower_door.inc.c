// tower_door.c.inc

void bhv_tower_door_loop(void) {
    if (o->oTimer == 0)
        o->oMoveAngleYaw -= 0x4000;

    // This is a shared, collectible wall. Only a real player's attack or
    // real-owned interaction may break it; clone contact cannot consume it.
    struct MarioState *realContact = nearest_colliding_mario_state_to_object(o);
    bool realStatus = (o->oInteractStatus & INT_STATUS_INTERACTED)
        && obj_has_real_player_interaction(o);
    bool realAttack = check_mario_attacking(&gMarioStates[0])
        || (realContact != NULL && check_mario_attacking(realContact));
    if (realStatus || realAttack) {
        obj_explode_and_spawn_coins(80.0f, 0);
        create_sound_spawner(SOUND_GENERAL_WALL_EXPLOSION);

        if (!realStatus) {
            network_send_collect_item(o);
        }
        o->oInteractStatus &= ~INT_STATUS_INTERACTED;
    }
}
