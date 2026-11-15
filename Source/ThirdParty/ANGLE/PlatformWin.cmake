# We're targeting Windows 10 which will have DirectX 11 on it so require that
# but make DirectX 9 optional

list(APPEND ANGLE_DEFINITIONS
    GL_APICALL=
    GL_API=
    NOMINMAX
)

# We're targeting Windows 10 which will have DirectX 11
list(APPEND ANGLE_SOURCES
    ${d3d11_backend_sources}
    ${d3d_shared_sources}

    ${angle_translator_hlsl_sources}

    ${libangle_gpu_info_util_sources}
    ${libangle_gpu_info_util_win_sources}
)

list(APPEND ANGLE_DEFINITIONS
    ANGLE_ENABLE_D3D11
    ANGLE_ENABLE_HLSL
)

list(APPEND ANGLEGLESv2_LIBRARIES dxguid dxgi)

# With the Coordinated Graphics compositor, the web process uses GL contexts from several
# threads at the same time (the compositor thread, and WebGL and canvas on the main thread).
# The D3D11 backend shares a single device context and state cache between all of them, so
# GL calls must be serialized, and the state dirtied whenever a different context is used.
if (USE_COORDINATED_GRAPHICS)
    list(APPEND ANGLE_DEFINITIONS
        ANGLE_ENABLE_SHARE_CONTEXT_LOCK=1
        ANGLE_FORCE_CONTEXT_CHECK_EVERY_CALL=1
    )
endif ()

# DirectX 9 support should be optional but ANGLE will not compile without it
list(APPEND ANGLE_SOURCES ${d3d9_backend_sources})
list(APPEND ANGLE_DEFINITIONS ANGLE_ENABLE_D3D9)
list(APPEND ANGLEGLESv2_LIBRARIES d3d9 synchronization)

# Use shared libraries
set(GLESv2_LIBRARY_TYPE SHARED)
set(EGL_LIBRARY_TYPE SHARED)
