// Generated scene handler tables.
#include "nerd_eacs.h"
#include "nerd_eacs_scenes.h"

#define ADD_SCENE(prefix, name, id) prefix##_scene_##name##_on_enter,
void (*const nerd_eacs_scene_on_enter_handlers[])(void*) = {
#include "scenes_config.h"
};
#undef ADD_SCENE

#define ADD_SCENE(prefix, name, id) prefix##_scene_##name##_on_event,
bool (*const nerd_eacs_scene_on_event_handlers[])(void*, SceneManagerEvent) = {
#include "scenes_config.h"
};
#undef ADD_SCENE

#define ADD_SCENE(prefix, name, id) prefix##_scene_##name##_on_exit,
void (*const nerd_eacs_scene_on_exit_handlers[])(void*) = {
#include "scenes_config.h"
};
#undef ADD_SCENE

const SceneManagerHandlers nerd_eacs_scene_handlers = {
    .on_enter_handlers = nerd_eacs_scene_on_enter_handlers,
    .on_event_handlers = nerd_eacs_scene_on_event_handlers,
    .on_exit_handlers = nerd_eacs_scene_on_exit_handlers,
    .scene_num = NerdEacsSceneCount,
};
