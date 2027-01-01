#ifndef OBJECT_COLLISION_H
#define OBJECT_COLLISION_H

int detect_player_hitbox_overlap(struct MarioState* local, struct MarioState* remote, f32 scale);
void detect_object_collisions(void);
void remove_object_collision_references(struct Object *removed);

// The legacy Object layout has only four contact pointers. Player/object
// contacts which do not fit are kept in a separate, frame-local overflow list
// so the clone and real-player interaction passes do not lose overlaps.
s32 object_collision_contact_count(struct Object *obj);
struct Object *object_collision_contact_at(struct Object *obj, s32 index);
s32 object_collision_has_contact(struct Object *a, struct Object *b);

#endif // OBJECT_COLLISION_H
