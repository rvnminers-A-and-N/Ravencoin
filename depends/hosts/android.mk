# The NDK names its armv7a compilers androideabi. Everything else uses the triplet.
ifeq ($(HOST),armv7a-linux-android)
android_CXX=$(ANDROID_TOOLCHAIN_BIN)/$(HOST)eabi$(ANDROID_API_LEVEL)-clang++
android_CC=$(ANDROID_TOOLCHAIN_BIN)/$(HOST)eabi$(ANDROID_API_LEVEL)-clang
else
android_CXX=$(ANDROID_TOOLCHAIN_BIN)/$(HOST)$(ANDROID_API_LEVEL)-clang++
android_CC=$(ANDROID_TOOLCHAIN_BIN)/$(HOST)$(ANDROID_API_LEVEL)-clang
endif
android_AR=$(ANDROID_TOOLCHAIN_BIN)/llvm-ar
android_RANLIB=$(ANDROID_TOOLCHAIN_BIN)/llvm-ranlib
android_NM=$(ANDROID_TOOLCHAIN_BIN)/llvm-nm
android_STRIP=$(ANDROID_TOOLCHAIN_BIN)/llvm-strip

# As for Linux: several packages are too old for C23. libc++ is linked statically,
# so that the binaries only need libraries every Android device has.
android_CFLAGS=-pipe -std=gnu17
android_CXXFLAGS=-pipe
android_LDFLAGS=-static-libstdc++

android_release_CFLAGS=-O2
android_release_CXXFLAGS=$(android_release_CFLAGS)

android_debug_CFLAGS=-O1
android_debug_CXXFLAGS=$(android_debug_CFLAGS)

android_cmake_system=Android
