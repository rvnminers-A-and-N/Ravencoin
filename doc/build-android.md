ANDROID BUILD NOTES
===================

This builds a full node for Android: `ravend`, `raven-cli` and `raven-tx` as Android executables, and an app that
runs the node on a phone. It's cross-compiled on Linux with Google's NDK; tested on Ubuntu 24.04 (26.04 not yet).

The depends support for Android comes from Bitcoin Core (Igor Cota, Block Mechanic and Hennadii Stepanov, MIT
license), which had it from 0.21 to 27 and removed it in 2024. The app is our own; see [Why not Qt](#why-not-qt).

What you need
-------------

    sudo apt install make automake cmake curl g++ libtool pkg-config python3 patch bison bsdextrautils lbzip2 unzip

The NDK, from [Google's site](https://developer.android.com/ndk/downloads), where the checksum is listed too:

    curl -O https://dl.google.com/android/repository/android-ndk-r30-linux.zip
    echo "5107f898313790e449e87eee2183d9a20602dee9  android-ndk-r30-linux.zip" | sha1sum -c
    unzip -q android-ndk-r30-linux.zip
    export ANDROID_NDK=$PWD/android-ndk-r30

r30 is the newest stable release (a long-term one), with clang 21. Every package the node needs builds with it
unchanged. Don't use anything older than r28: those don't align the binaries for 16 KB memory pages by default, which
Google Play requires and some devices need.

The app also needs JDK 17 or newer, Gradle 9.4.1 or newer and the Android SDK with `platforms;android-37.0` and
`build-tools;37.0.0`.

Dependencies
------------

    export ANDROID_TOOLCHAIN_BIN=$ANDROID_NDK/toolchains/llvm/prebuilt/linux-x86_64/bin
    export ANDROID_API_LEVEL=28
    make -C depends HOST=aarch64-linux-android -j10

The hosts are:

| HOST | Android ABI | For |
|---|---|---|
| aarch64-linux-android | arm64-v8a | practically every phone |
| armv7a-linux-android | armeabi-v7a | 32-bit phones; see [Phones](#phones) before you use it |
| x86_64-linux-android | x86_64 | the emulator, some Chromebooks |

API level 28 (Android 9) is the lowest that is tested. It's also the first with `getrandom`/`getentropy` in the C
library. `NO_QT=1` leaves out qrencode and protobuf, which the node doesn't use.

The node
--------

    ./autogen.sh
    mkdir build-android && cd build-android
    CONFIG_SITE=$PWD/../depends/aarch64-linux-android/share/config.site ../configure --prefix=/ --without-gui --disable-bench --with-tx --disable-man
    make -j10

The programs are position-independent and only need `libc.so`, `libm.so` and `libdl.so` from the device; everything
else is linked statically.

The app
-------

    export JAVA_HOME=/path/to/jdk ANDROID_HOME=/path/to/sdk
    contrib/android/build-apk.sh build-android

Several build directories, one per ABI, give one APK for all of them (arm64-v8a and x86_64 together: 14 MB). The result is
`contrib/android/app/build/outputs/apk/debug/app-debug.apk`, signed with the debug key of the SDK. There's no release
key here and no configuration for one: who publishes the app signs it on their own machine.

Tests without a phone
---------------------

ARM programs run on the build machine with qemu-user and the C library of a system image, with no Android running.
Unpack an arm64-v8a system image (for example `system-images;android-34;aosp_atd;arm64-v8a`), take
`/system/bin/bootstrap/linker64` and `/system/lib64/bootstrap/*.so` out of its system partition, and put them into
`sysroot/system/bin` and `sysroot/system/lib64`. Then:

    export TMPDIR=/tmp
    qemu-aarch64-static -L sysroot src/test/test_raven --run_test=kawpow_tests
    qemu-aarch64-static -L sysroot src/test/test_raven
    qemu-aarch64-static -L sysroot src/ravend -regtest -listen=0 -connect=0 -dnsseed=0 -server

For armv7a there's no 32-bit ARM C library in current images; build it statically for qemu, with
`--disable-hardening LDFLAGS="-static -Wl,--wrap=personality"` and an object that defines
`int __wrap_personality(unsigned long p) { return 0; }` in `LIBS`. The wrapper is for qemu-user only, never for a phone.

`TMPDIR` is needed on a device as well (`/data/local/tmp`): Android has no `/tmp`. x86_64 programs run at full speed
with the x86_64 image's own linker: `LD_LIBRARY_PATH=sysroot/system/lib64 sysroot/system/bin/linker64 src/test/test_raven`.

For the app, use the emulator with an x86_64 APK. Debug builds take commands, always on regtest:

    adb install -g app-debug.apk
    adb shell am start -n org.ravencoin.fullnode.debug/org.fullnode.MainActivity --es command start --ez wallet true
    adb shell am start -n org.ravencoin.fullnode.debug/org.fullnode.MainActivity --es command stop

Without hardware virtualisation, the emulator needs `-accel off` and `ANDROID_I_WANT_MY_TCG=yes` in the environment,
and only images up to Android 9 start in time (Android 14 gives up on its APEX packages).

How the app works
-----------------

`contrib/android` has no dependencies. A foreground service (type `specialUse`) starts the node as a child process and
asks it for its state over RPC, with the cookie in the app's private directory. The node listens for RPC on 127.0.0.1
only and for peers not at all (`-listen=0`, `-maxconnections=10`). The stop button sends `stop` and waits up to five
minutes. If Android kills the app, the system restarts the service, which starts the node again, or goes on with it if
it's still there.

The node is an executable, but packaged as `lib/ABI/libravend.so`: since Android 10 an app may only execute what the
package manager has installed.

Settings: network (debug builds start with regtest, others with the main network), pruning and its size, unmetered
networks only (on by default), only while charging, stop below 20 % battery (on), keep the processor awake (on), wallet
(off). If the network or the charger goes away, the node stays up with networking switched off; below 300 MB of free
storage it's stopped.

### Why not Qt

Bitcoin Core had a Qt build for Android and removed it in 2024, unmaintained. Here it would mean Qt 5.12, which knows
neither the NDK's layout since r22 nor the storage and service rules of current Android, and whose Java part doesn't
build with today's Gradle plugin; and the result would be a desktop window on a phone, that stops when the user looks
at another app. The daemon in a service has none of these problems and leaves the Qt sources alone. A phone interface
for the wallet can be added to this app over RPC.

Phones
------

What a main network node needs. The sizes are from full x86_64 nodes of both chains (Nov 2026; the Ravencoin one was
still syncing, so its numbers grow), times from one core of a 2.2 GHz Xeon E5-2660 (2012). Nothing has been
measured on a phone yet.

| | Ravencoin | Evrmore |
|---|---|---|
| Block and undo files, everything | 43 GB and more | 4.9 GB |
| Block index | 870 MB | 480 MB |
| Chain state | 1.9 GB | 350 MB |
| Assets, messages, rewards | 10 MB | 3 MB |
| Pruned to 2 GB, in all | about 5 GB | about 3 GB |
| Memory of the running node | 2.2 GB | 610 MB |
| of that, headers (estimate: 240 bytes each) | 1.1 GB | 510 MB |
| Proof of work light cache now | 87 MB, +128 KB per 7,500 blocks | 38 MB, +128 KB per 12,000 blocks |
| Build that cache, once per epoch | 8 s | 4 s |
| Verify one block's proof of work | 11 to 22 ms | 10 to 20 ms |
| The same from the mix hash only | 2.5 µs | 2.5 µs |

- **Memory.** Ravencoin wants a phone with 8 GB, and can't work with 4 GB. Evrmore works with 4 GB. A 32-bit phone
  (armv7a) has no room for Ravencoin's headers; that build is for Evrmore and regtest. Only the light cache is needed,
  never the gigabytes of the DAG: that's for miners.
- **First sync.** Headers come first, and each one above the highest checkpoint that's already in the index gets the
  full proof of work check. New headers always are above it, so this is done for all of them: about 3.3 million for
  Ravencoin, that's 10 to 20 hours of one core, and 2.1 million for Evrmore, 6 to 12 hours. Blocks below the last
  checkpoint then only get the mix hash check. Sync on a charger and Wi-Fi, or copy a synced data directory.
- **Data.** A pruned node downloads everything once: 43 GB and 4.9 GB. After that, the 1,440 blocks of a day are
  roughly 3 to 15 MB on both chains, plus transactions and the connections themselves. Wi-Fi only is the default.
- **Pruning** works with `-assetindex`, `-addressindex`, `-spentindex` and `-timestampindex` if they are on from the
  start, because they are written while blocks are connected. Only `-txindex` is refused. Changing one of them later
  needs a reindex, and a pruned node has to download everything again for it. Assets, restricted assets and balances
  don't need old blocks. The scan of all blocks for the message channels of the wallet's assets,
  importing keys with a rescan, and `getblock` for old blocks do. A pruned node offers no blocks to others.
- **Background.** The foreground service and its notification keep the node out of Android's background limits, and the
  wake lock keeps it going in standby. Doze couldn't be tested (the emulator image has deep idle switched off); if it
  cuts the network, the node catches up afterwards. The user can exempt the app from battery optimisation. Some makers'
  battery savers stop apps anyway.
- **Wallet.** Off by default. The data directory is private to the app, excluded from backups and device transfers, and
  gone when the app is removed. Encrypt the wallet, keep a backup elsewhere, and keep amounts for a phone on it. The
  RPC port is open to other apps on the device; they can't read the cookie.

What was tested
---------------

On Ubuntu 24.04 (build containers), NDK r30, API level 28, 2026-12-01 to 12-04:

| | arm64-v8a | x86_64 | armv7a |
|---|---|---|---|
| depends (all packages above) | builds | builds | builds |
| ravend, raven-cli, raven-tx, test_raven | build | build | not built yet (src/algo/sha2.c needed a fix first) |
| unit tests | 326 pass (qemu-user, Android 14 bionic) | 326 pass (Android 14 bionic, native) | |
| regtest: mine, send, issue, transfer, encrypt, restart, stop | passes (qemu-user) | passes | |
| KawPoW test vectors (kawpow_tests) | pass | pass | |
| 87 main net headers, epochs 170 to 550, full light verification | all valid; the same results from the PoW code built for arm64-v8a, armv7a and x86_64 Android and for x86_64 Linux | | |
| app in the emulator (Android 9, software emulation) | | installs, starts the node in the foreground service, mines/sends/issues over RPC, stops it, starts it again, no process left after force-stop | |
