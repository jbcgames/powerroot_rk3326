set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)

set(RK3326_SYSROOT "/opt/rk3326-sysroot" CACHE PATH "Path to RK3326 target sysroot")
set(CMAKE_SYSROOT "${RK3326_SYSROOT}")

set(CMAKE_C_COMPILER aarch64-linux-gnu-gcc)
set(CMAKE_CXX_COMPILER aarch64-linux-gnu-g++)

set(CMAKE_FIND_ROOT_PATH "${RK3326_SYSROOT}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

set(ENV{PKG_CONFIG_DIR} "")
set(ENV{PKG_CONFIG_LIBDIR} "${RK3326_SYSROOT}/usr/lib/aarch64-linux-gnu/pkgconfig:${RK3326_SYSROOT}/usr/share/pkgconfig")
set(ENV{PKG_CONFIG_SYSROOT_DIR} "${RK3326_SYSROOT}")

set(CMAKE_C_FLAGS_INIT "-mcpu=cortex-a35 -mtune=cortex-a35")
set(CMAKE_CXX_FLAGS_INIT "-mcpu=cortex-a35 -mtune=cortex-a35")

# Prevent GLIBCXX_3.4.34 symbol dependency from Ubuntu 26.04 GCC 15 against RK3326 GLIBCXX_3.4.33
set(CMAKE_EXE_LINKER_FLAGS_INIT "-static-libstdc++ -static-libgcc -Wl,-rpath-link,${RK3326_SYSROOT}/lib/aarch64-linux-gnu -Wl,-rpath-link,${RK3326_SYSROOT}/usr/lib/aarch64-linux-gnu")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "-static-libstdc++ -static-libgcc -Wl,-rpath-link,${RK3326_SYSROOT}/lib/aarch64-linux-gnu -Wl,-rpath-link,${RK3326_SYSROOT}/usr/lib/aarch64-linux-gnu")
