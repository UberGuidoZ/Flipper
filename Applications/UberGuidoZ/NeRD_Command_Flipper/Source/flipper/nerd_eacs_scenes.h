#pragma once

#include <gui/scene_manager.h>

// Scene enum.
#define ADD_SCENE(prefix, name, id) NerdEacsScene##id,
typedef enum {
#include "scenes_config.h"
    NerdEacsSceneCount,
} NerdEacsScene;
#undef ADD_SCENE

// Per-scene handler prototypes.
#define ADD_SCENE(prefix, name, id)                           \
    void prefix##_scene_##name##_on_enter(void* context);     \
    bool prefix##_scene_##name##_on_event(void* context, SceneManagerEvent event); \
    void prefix##_scene_##name##_on_exit(void* context);
#include "scenes_config.h"
#undef ADD_SCENE
