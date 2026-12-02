# GCC 16.2.0 Android 宿主构建记录

这是 `gcc` 包的构建说明。目标不是交叉编译器，而是 **在 Android 上运行的 GCC 16.2.0**。

## 组成

| 组件 | 版本/来源 |
| --- | --- |
| GCC | 16.2.0 |
| Binutils | GNU binutils 2.45 |
| 宿主编译器 | NDK r30 Clang 21 |
| Android target | `aarch64-linux-android28` |
| GMP/MPFR/MPC | 用 NDK Clang 为 Android 重建 |
| 目标运行时 | NDK bionic sysroot + compiler-rt builtins |
| 宿主运行时 | `libc++_shared.so`（动态 bionic） |

当前是 **动态 bionic 宿主版**，不是静态版；只启用 C 前端。

## 构建步骤

### 1. 准备源码

```sh
mkdir -p .toolchains/gcc-src
cd .toolchains/gcc-src
curl -LO https://mirrors.tuna.tsinghua.edu.cn/gnu/gcc/gcc-16.2.0/gcc-16.2.0.tar.xz
tar -xf gcc-16.2.0.tar.xz

cd ../
mkdir -p binutils-src
cd binutils-src
curl -LO https://mirrors.tuna.tsinghua.edu.cn/gnu/binutils/binutils-2.45.tar.xz
tar -xf binutils-2.45.tar.xz
```

### 2. 为 Android 构建 GMP/MPFR/MPC

```sh
NDK=$PWD/.toolchains/android-ndk-r30/toolchains/llvm/prebuilt/linux-x86_64
PREFIX=$PWD/.toolchains/android-host-deps
CC=$NDK/bin/aarch64-linux-android28-clang
```

分别对 gmp 6.3.0、mpfr 4.2.2、mpc 1.4.1：

```sh
./configure --host=aarch64-linux-android --prefix=$PREFIX \
  CC=$CC CFLAGS='-O2 -fPIE' --disable-shared --enable-static \
  --with-gmp=$PREFIX --with-mpfr=$PREFIX
make -j8 && make install
```

### 3. 构建 binutils

先构建 x86 上跑的 target binutils：

```sh
../binutils-src/binutils-2.45/configure \
  --target=aarch64-linux-android \
  --prefix=$PWD/.toolchains/aarch64-android-binutils \
  --disable-nls --disable-werror --disable-gdb --disable-gprof \
  --disable-gold --disable-libdecnumber --disable-readline --disable-sim
make -j8 all-binutils all-gas all-ld && make install-gas install-ld
```

再构建 Android 上跑的 binutils：

```sh
../binutils-src/binutils-2.45/configure \
  --build=x86_64-pc-linux-gnu \
  --host=aarch64-linux-android28 \
  --target=aarch64-linux-android28 \
  --prefix=$PWD/.toolchains/aarch64-android-host-binutils \
  --disable-nls --disable-werror --disable-gdb --disable-gprof \
  --disable-gold --disable-libdecnumber --disable-readline --disable-sim \
  CC=$NDK/bin/aarch64-linux-android28-clang \
  CXX=$NDK/bin/aarch64-linux-android28-clang++ \
  CFLAGS='-O2 -fPIE' LDFLAGS='-pie'
make -j8 all-binutils all-gas all-ld && make install-gas install-ld install-binutils
```

注意给 `aarch64-linux-android28-ar` 等版本化名字建 symlink，指向 NDK 的 `llvm-ar`/`llvm-ranlib`/`llvm-nm`。

### 4. 配置 GCC

```sh
../gcc-src/gcc-16.2.0/configure \
  --build=x86_64-pc-linux-gnu \
  --host=aarch64-linux-android28 \
  --target=aarch64-linux-android28 \
  --prefix=$PWD/.toolchains/aarch64-android-host-gcc \
  --enable-languages=c \
  --disable-bootstrap --disable-multilib --disable-shared \
  --disable-libgcc --disable-libstdc++-v3 --disable-libatomic \
  --disable-libgomp --disable-libquadmath --disable-libssp \
  --disable-libvtv --disable-libsanitizer --disable-graphite \
  --disable-nls --disable-lto --disable-fixincludes \
  --with-gmp=$PWD/.toolchains/android-host-deps \
  --with-mpfr=$PWD/.toolchains/android-host-deps \
  --with-mpc=$PWD/.toolchains/android-host-deps \
  --with-sysroot=$NDK/sysroot \
  --with-as=$PWD/.toolchains/aarch64-android-binutils/bin/aarch64-linux-android-as \
  --with-ld=$PWD/.toolchains/aarch64-android-binutils/bin/aarch64-linux-android-ld \
  CC=$NDK/bin/aarch64-linux-android28-clang \
  CXX=$NDK/bin/aarch64-linux-android28-clang++ \
  CFLAGS='-O2 -fPIE' CXXFLAGS='-O2 -fPIE'
```

### 5. 关键补丁：PIE 链接

GCC 生成 Makefile 后，把 `gcc/Makefile` 里：

```make
PICFLAG = -fno-PIE
LD_PICFLAG = -no-pie
```

改成：

```make
PICFLAG = -fPIE
LD_PICFLAG = -pie
```

不改会触发 LLD：

```text
improper alignment for relocation R_AARCH64_LDST64_ABS_LO12_NC
```

然后：

```sh
PATH=$PWD/.toolchains/aarch64-android-binutils/bin:$PATH \
make -j8 all-gcc LANGUAGES=c
```

`make all-gcc` 最后可能卡在 `s-selftest-c`，因为自检想用构建树里的交叉 `xgcc` 跑 target 自检；但此时 `gcc/xgcc`、`gcc/cc1`、`collect2`、`lto-wrapper`、`specs` 已经产出，可以手工收集。

### 6. 组装 sysroot

```sh
mkdir -p toolchain/libexec/gcc/aarch64-linux-android28/16.2.0
cp gcc-build/gcc/xgcc            toolchain/bin/xgcc
cp gcc-build/gcc/cc1             toolchain/libexec/gcc/aarch64-linux-android28/16.2.0/
cp gcc-build/gcc/collect2        toolchain/libexec/gcc/aarch64-linux-android28/16.2.0/
cp gcc-build/gcc/lto-wrapper     toolchain/libexec/gcc/aarch64-linux-android28/16.2.0/
cp gcc-build/gcc/specs           toolchain/libexec/gcc/aarch64-linux-android28/16.2.0/
```

目标 sysroot：

- 复制 NDK `sysroot/usr/include`；
- 打补丁 `android/versioning.h`：GCC 不认 `__BIONIC_AVAILABILITY(__what, ...)`，把该宏展开为空；
- 编译时定义 `_Nonnull`/`_Nullable`/`_Null_unspecified` 为空；
- 复制 NDK `libc.so`/`libm.so`/`libdl.so`，先 `llvm-objcopy --strip-debug`，否则 BFD 会因 zstd 压缩调试段报 `file format not recognized`；
- `libgcc.a` 用 NDK `libclang_rt.builtins-aarch64-android.a`；
- `crtbegin.o`/`crtend.o` 用 NDK `crtbegin_dynamic.o`/`crtend_android.o`；
- PIE 需要 `Scrt1.o`（空对象）、`crtbeginS.o`（crtbegin_dynamic）、`crtendS.o`（crtend_android）；
- `libatomic_asneeded.a` 可先复制 `libgcc.a` 占位。

### 7. 包装脚本

`bin/gcc` 是 shell 包装，负责：

```sh
export LD_LIBRARY_PATH="$DIR/lib64"
export PATH="$DIR/bin:$PATH"
export COMPILER_PATH=...
export LIBRARY_PATH=...
exec /system/bin/linker64 "$DIR/bin/xgcc" \
  -B"$DIR/bin/" -B"$DIR/libexec/gcc/..." -B"$DIR/lib/gcc/..." \
  --sysroot="$DIR/sysroot" \
  -D__ANDROID_API__=28 -D__ANDROID_MIN_SDK_VERSION__=28 \
  -D_Nonnull= -D_Nullable= -D_Null_unspecified= \
  -fPIE -pie -fno-use-linker-plugin \
  -Wl,-dynamic-linker,/system/bin/linker64 \
  -isystem "$DIR/sysroot/usr/include/aarch64-linux-android" "$@"
```

`-fno-use-linker-plugin` 必须有，否则 collect2 会把 `lto-wrapper` 当共享库插件传给 ld。

## 验证

```sh
gcc --version
# xgcc (GCC) 16.2.0

gcc hello.c -o hello
./hello
# hello gcc on android
```

App UID 下通过执行垫片也能完成编译和运行，不需要 root/ADB。

## 限制

- 只启用 C 前端，没有 `cc1plus`/`libstdc++`。
- 动态 bionic 宿主，依赖 `libc++_shared.so`，不是静态版。
- 目标 `libgcc` 用 compiler-rt builtins 顶替，部分 GCC 特有运行时/异常场景可能不完整。
- 目标库是 Android API 28 bionic；生成的是 PIE 动态程序。

## Linux/Windows 交叉编译包

在同一个 Android aarch64 宿主 GCC 构建流程上，把 `--target` 换成目标三元组，
并用 `--enable-languages=c`、`--disable-libgcc` 只构建宿主侧 GCC：

| 包 | target | 安装后命令 |
| --- | --- | --- |
| `gcc-linux64` | `x86_64-linux-gnu` | `x86_64-linux-gnu-gcc` |
| `gcc-linux32` | `i686-linux-gnu` | `i686-linux-gnu-gcc` |
| `gcc-linux-arm64` | `aarch64-linux-gnu` | `aarch64-linux-gnu-gcc` |
| `gcc-linux-armhf` | `arm-linux-gnueabihf` | `arm-linux-gnueabihf-gcc` |
| `gcc-mingw64` | `x86_64-w64-mingw32` | `x86_64-w64-mingw32-gcc` |
| `gcc-mingw32` | `i686-w64-mingw32` | `i686-w64-mingw32-gcc` |

- 目标 `as`/`ld` 用 binutils 2.45 以 `--host=aarch64-linux-android28 --target=<目标>`
  构建；构建期另建 x86 宿主的同名 binutils 供 GCC configure/make 的目标探测使用。
- 每个 Linux 包自带私有 `sysroot/<target>/usr/{include,lib}`（x86_64/i686 用
  宿主机 glibc 2.42，arm64/armhf 用 Debian 2.43 glibc + 6.12 内核头）和配套
  libgcc/CRT；驱动使用的 `as`/`ld` 别名放在
  `libexec/gcc/<target>/16.2.0/tools/`，不占用共享 `bin` 名。
- 驱动器仍由 `xgcc` 改名后的 `bin/xgcc-<target>` 提供，包装脚本只用
  `--sysroot`、`-isystem` 和包内 `-B` 路径，在 App UID + 执行垫片下可直接编译。
- x86_64/i686 包默认 `-fPIE`；aarch64/armhf 用 GCC 默认非 PIE 链接。
