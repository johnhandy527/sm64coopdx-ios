// music_touch.c.inc

void bhv_play_music_track_when_touched_loop(void) {
    if (o->oAction == 0) {
        struct Object *realPlayer = nearest_player_to_object(o);
        f32 distanceToRealPlayer = realPlayer
            ? dist_between_objects(o, realPlayer) : 25000.0f;
        if (distanceToRealPlayer < 200.0f) {
            play_puzzle_jingle();
            o->oAction++;
        }
    }
}
