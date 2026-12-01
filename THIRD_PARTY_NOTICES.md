# 第三方组件

本项目 vendored 的第三方源码位于 `third_party/`，构建时不需要联网。以下是主要组件和许可证位置。

| 组件 | 版本 | 许可证 | 文件 |
| --- | --- | --- | --- |
| SDL3 | 3.4.18 | zlib | `third_party/SDL/LICENSE.txt` |
| SDL3 Android Java 壳 | 3.4.18 | zlib | `third_party/SDL/android-project/...`，Java 文件已复制到 `app/src/main/java/org/libsdl/app/` |
| FreeType | 2.13.3 | FTL / GPLv2 | `third_party/freetype/docs/FTL.TXT`、`docs/GPLv2.TXT` |
| Mbed TLS | 3.6.4 | Apache-2.0 | `third_party/mbedtls/LICENSE` |
| yyjson | 0.13.0 | MIT | `third_party/yyjson/LICENSE` |

说明：

- `third_party/mbedtls/framework/CMakeLists.txt` 是本地占位文件：GitHub 源码归档不含 framework 子模块，而我们只构建库、关闭 tests/programs，因此不需要该子模块。需要跑 mbedTLS 测试时从 `.gitmodules` 恢复。
- Android SDK、NDK、模拟器和系统镜像由 Google 以各自 SDK 许可证提供，放在 `.toolchains/`，不随源码提交。
- UI 使用系统 CJK 字体（Noto Sans CJK 等），项目不打包字体文件。
- 生成的 APK 使用 debug keystore 仅用于本地验证；正式发布请替换签名与 keystore。
