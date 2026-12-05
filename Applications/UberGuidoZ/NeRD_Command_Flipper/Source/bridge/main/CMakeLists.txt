idf_component_register(
    SRCS "nerd_bridge.c"
    INCLUDE_DIRS "." "../../core"   # for the shared nerd_bridge_proto.h
    REQUIRES bt driver nvs_flash
)
