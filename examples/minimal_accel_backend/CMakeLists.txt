add_executable(minimal_accel_backend ../minimal_app/main.c device.c)
target_compile_definitions(minimal_accel_backend PRIVATE WITH_EXTENSION)
host_router(minimal_accel_backend)
