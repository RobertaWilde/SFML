# 场景隔离的纹理上传子系统（Texture Upload Pipeline）

本目录提供纯 C++17（仅需 pthread）的场景纹理上传实现与验收测试，对应题目四项要求：
场景间纹理互不干扰、并发上传互不覆盖、被篡改的纹理描述被拒绝、上传带宽有上限。
完整说明见后续章节。

## 代码位置

- 公共头文件：`include/SFML/TextureUpload/`
  - `TextureUploadTypes.hpp`：场景 id、纹理 id、像素格式、拒绝原因、`UploadResult` 等类型。
  - `TextureDescriptor.hpp`：纹理描述符、CRC-32、描述符校验。
  - `BandwidthLimiter.hpp`：令牌桶带宽限流器（支持注入时间点的非阻塞判定与并发阻塞获取）。
  - `SceneTextureStore.hpp`：单个场景私有的纹理命名空间与存储。
  - `TextureUploadService.hpp`：门面服务，串联场景路由、校验、限速分块与提交。
- 实现：`src/SFML/TextureUpload/` 下同名 `.cpp`。
- 验收测试：`test/TextureUpload/TextureUpload.test.cpp`（Catch2 v2.13.10 单头，
  离线 vendored 在 `test/TextureUpload/third_party/catch2/catch.hpp`）。
- 构建与 CTest 注册：`test/TextureUpload/CMakeLists.txt`。

这套代码不依赖 SFML 的 Graphics/Window/OpenGL，也不依赖 freetype 等系统库，
可以在无显示、无 GL 的环境里直接编译运行，验证的是上传数据面的正确性。

## 四条需求是怎么保证的

场景隔离：每个场景在 `TextureUploadService` 中对应一个独立的 `SceneTextureStore`，
各自持有 `name -> TextureId` 与 `TextureId -> StoredTexture` 两张表和一把互斥锁，
不与任何其他场景共享 map、缓冲或全局缓存。同名纹理（例如两个场景都叫 `main`）
在两个 store 里是两条互不相干的记录；读取时必须带场景 id，跨场景用 A 的纹理 id
在 B 中查询必然失败。测试 `Two scenes using the same texture name stay fully isolated`
与 `Reported symptom: A scene image never renders through scene B` 逐字节核对了这一点。

并发互不覆盖：每次上传通过原子计数器拿到进程内唯一的 `TextureId`，并把载荷复制成
该纹理私有的 `vector<uint8_t>`，没有共享临时缓冲或固定槽位。不同名字的并发上传
各自落盘，测试 `Concurrent distinct uploads are all stored without overwrite`
用 16 线程乘 25 个上传（400 张不同图案）验证全部成功、id 唯一、回读逐字节一致。
同一名字的并发竞争由 store 内锁做 check-and-insert 串行化：恰好一个赢家提交，
其余线程收到 `NameConflict`，赢家数据完好，见
`Concurrent uploads of one name elect exactly one winner`（5 轮、每轮 12 线程）。
两个场景同名并发的用例 `Concurrent same-name uploads to two scenes never cross`
跑 32 轮双线程对撞。

篡改描述被拒绝：`TextureDescriptor` 带 magic、版本、像素格式、宽高、声明字节数和
载荷 CRC-32。入库前 `validateUpload` 依次校验 magic、版本、格式、尺寸上限、
`payloadBytes == width*height*bytesPerPixel(format)`、声明大小与真实载荷长度一致、
以及 `checksum == CRC32(payload)`（CRC-32/ISO-HDLC，`123456789` 的标准值
`0xCBF43926` 有锚定测试）。篡改任一字段或翻转载荷字节都会得到具体的
`RejectReason`，且不写入任何纹理、不消耗带宽额度。覆盖用例见
`Well-formed descriptors validate and every tamper class is rejected` 与
`Service rejects tampered descriptors and stores nothing`。

带宽上限：所有上传共用服务内的一个 `BandwidthLimiter` 令牌桶，按 `chunkBytes`
分块，每块 `acquire` 后才传输，因此聚合吞吐被 `maxBytesPerSecond` 约束，
`burstBytes` 控制突发。`maxUploadBytes` 是单纹理硬上限，超限直接拒绝。
确定性算术用例 `Token bucket arithmetic enforces the rate on a deterministic clock`
用合成时间点验证补充与突发上限；真实节奏用例
`Upload transfer is paced by the configured bandwidth cap` 以 16 KiB/s 传 32 KiB，
断言实际耗时不少于 800 ms 且数据完整；`Concurrent acquire calls share one bucket
and account every byte` 验证多线程记账不丢字节。

## 构建与运行

方式一：CMake + CTest（推荐，已在本机验证）

```bash
cmake -S test/TextureUpload -B /tmp/texture-upload-build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build /tmp/texture-upload-build -j
ctest --test-dir /tmp/texture-upload-build --output-on-failure
```

只跑某一组用例（Catch2 标签过滤）：

```bash
/tmp/texture-upload-build/texture_upload_tests "[concurrency]"
/tmp/texture-upload-build/texture_upload_tests "[isolation]"
/tmp/texture-upload-build/texture_upload_tests "[integrity]"
/tmp/texture-upload-build/texture_upload_tests "[bandwidth]"
```

方式二：直接用 g++ 编译（无需 CMake）

```bash
g++ -std=c++17 -O2 -Wall -Wextra -Wpedantic -Wshadow \
  -isystem test/TextureUpload/third_party -Iinclude \
  test/TextureUpload/TextureUpload.test.cpp \
  src/SFML/TextureUpload/TextureDescriptor.cpp \
  src/SFML/TextureUpload/BandwidthLimiter.cpp \
  src/SFML/TextureUpload/SceneTextureStore.cpp \
  src/SFML/TextureUpload/TextureUploadService.cpp \
  -pthread -o /tmp/texture_upload_tests
/tmp/texture_upload_tests
```

并发安全与未定义行为的额外核验：

```bash
# ThreadSanitizer（CMake 选项）
cmake -S test/TextureUpload -B /tmp/tu-tsan -G Ninja -DTEXTURE_UPLOAD_SANITIZE_THREAD=ON
cmake --build /tmp/tu-tsan -j && ctest --test-dir /tmp/tu-tsan --output-on-failure

# AddressSanitizer + UndefinedBehaviorSanitizer（CMake 选项）
cmake -S test/TextureUpload -B /tmp/tu-asan -G Ninja -DTEXTURE_UPLOAD_SANITIZE_ADDRESS=ON
cmake --build /tmp/tu-asan -j && ctest --test-dir /tmp/tu-asan --output-on-failure
```

当前验证结果：普通构建 13 个用例 / 2423 条断言全部通过；连续 5 次运行退出码均为 0；
ThreadSanitizer 全套通过且无 data race 报告；ASan+UBSan 全套通过；CMake/CTest
与两种 sanitizer 的 CMake 链路均通过。

## 最小使用示例

```cpp
#include <SFML/TextureUpload/TextureUploadService.hpp>

using namespace sf::TextureUpload;

TextureUploadConfig config;
config.maxBytesPerSecond = 1024 * 1024; // 1 MiB/s 总上传上限
TextureUploadService service(config);
service.registerScene("scene-a");
service.registerScene("scene-b");

std::vector<std::uint8_t> pixelsA(64 * 64 * 4, 0xA1);
auto resultA = service.uploadPixels("scene-a", "logo", 64, 64, PixelFormat::RGBA8, pixelsA);

std::vector<std::uint8_t> pixelsB(32 * 32 * 4, 0x42);
auto resultB = service.uploadPixels("scene-b", "logo", 32, 32, PixelFormat::RGBA8, pixelsB);

std::vector<std::uint8_t> shownInB;
service.readPixels("scene-b", "logo", shownInB); // 得到的一定是 B 的图
```

示例里的 `resultA`、`resultB` 实际使用时应检查 `accepted()`；上面为展示调用链省略了判断。
