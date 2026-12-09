# Included before OptionsCommon.cmake, so that its C++ standard library detection sees libc++.

# Experimental: build WebKit's C++ against LLVM's libc++ instead of the Microsoft STL. WIN_LIBCXX_DIR names a
# libc++ built for windows-msvc, laid out as include/c++/v1, lib/c++.lib and bin/c++.dll. Swift's C++ interop has to
# see the same libc++, and looks for it in <Swift SDK>/usr/include/c++/v1, so this is normally that SDK's usr
# directory. Dependencies from vcpkg keep using the Microsoft STL: none of them exposes C++ standard library types
# in its API, so the two can share a process.
set(WIN_LIBCXX_DIR "" CACHE PATH "libc++ for windows-msvc to build against instead of the Microsoft STL")
if (WIN_LIBCXX_DIR)
    if (NOT EXISTS "${WIN_LIBCXX_DIR}/include/c++/v1/__config" OR NOT EXISTS "${WIN_LIBCXX_DIR}/lib/c++.lib")
        message(FATAL_ERROR "WIN_LIBCXX_DIR (${WIN_LIBCXX_DIR}) has no libc++ (include/c++/v1/__config, lib/c++.lib)")
    endif ()
    message(STATUS "Using libc++ from ${WIN_LIBCXX_DIR}")

    # -isystem puts libc++ ahead of Clang's own headers and of the -imsvc/INCLUDE directories, where the Visual C++
    # directory holds both vcruntime, which libc++ builds on, and the Microsoft STL, which it replaces.
    string(APPEND CMAKE_CXX_FLAGS " /clang:-isystem${WIN_LIBCXX_DIR}/include/c++/v1")

    # libc++'s headers ask for c++.lib with #pragma comment(lib), so the linker only needs to find it.
    foreach (_type EXE SHARED MODULE)
        string(APPEND CMAKE_${_type}_LINKER_FLAGS " -libpath:${WIN_LIBCXX_DIR}/lib")
    endforeach ()
    string(APPEND CMAKE_Swift_FLAGS " -Xcc -stdlib=libc++ -L ${WIN_LIBCXX_DIR}/lib")

    file(COPY "${WIN_LIBCXX_DIR}/bin/c++.dll" DESTINATION "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}")
endif ()
