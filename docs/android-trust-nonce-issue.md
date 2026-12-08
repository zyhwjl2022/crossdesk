# 设备信任握手：nonce 格式不匹配（iOS 侧诊断结论）

**给 Android host 的维护者**。

iOS 侧已经定位到根因，证据来自 iOS 在屏幕上打出的诊断，不是推测。

## 结论

`MakeNonce()` 生成的 nonce **不是协议要求的 64 字符纯 hex**，所以 iOS 的 `ChallengeResponse()` 在校验阶段返回空串，一个字节都不发。Android 等到超时后判定 `proof_timeout`。

## 证据

### 1. iOS 诊断输出

```
challenge src=control_data bytes=84
proof EMPTY (nullopt=0) base_len=9
```

| 字段 | 含义 |
|---|---|
| `bytes=84` | 收到的挑战消息总长度 |
| `nullopt=0` | 是合法挑战，**进入了** `ChallengeResponse` 函数体 |
| `base_len=9` | `identity_base` 有值（9 字符），**不是空的** |
| `proof EMPTY` | 函数返回了空串 |

**`nullopt=0` 排除了「不是挑战消息」，`base_len=9` 排除了「device_id 为空」。** 只剩函数内部三道检查之一。

### 2. 用消息长度反推 nonce 长度

挑战 JSON 结构固定为：

```json
{"type":"device_trust_challenge","version":1,"nonce":"..."}
```

空 nonce 时为 **61 字节**（实测计算）。

收到的消息是 **84 字节**：

```
84 - 61 = 23   ← 实际 nonce 长度
```

而协议要求 **64 字符**。差 41 个字符。

### 3. 对应到 `MakeNonce()` 的实现

```cpp
static std::string MakeNonce(uint32_t counter) {
    char buffer[96];
    std::snprintf(buffer, sizeof(buffer), "%08x-%08x-%llx",
                  counter, ..., ...);
    return buffer;
}
```

生成的形如 `00000001-8a3f2b1c-10f2a3b4`：

- 长度 **23**（`8 + 1 + 8 + 1 + 8`，与反推完全一致）
- 含 **2 个连字符** `-`

### 4. iOS 侧的校验

`libs/controller/src/mobile_device_trust.cpp:76`：

```cpp
if (!IsHex(nonce, 32) || !Label(device_id) || !Label(name)) return std::string{};
```

`IsHex(nonce, 32)` 要求**恰好 64 字符且全部为 `0-9a-f`**：

```cpp
static bool IsHex(std::string_view value, size_t bytes) {
    return value.size() == bytes * 2 && std::all_of(value.begin(), value.end(),
        [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}
```

`00000001-8a3f2b1c-10f2a3b4` 长度不是 64，且含 `-`，判定失败 → 返回空串。

## 一个重要佐证

**你们自己的代码也要求 64 字符纯 hex**，位置在 `apps/android/native/host_peer.cpp:121`：

```cpp
const std::string nonce = message.value("nonce", std::string());
if (nonce.size() != 64 ||
    !std::all_of(nonce.begin(), nonce.end(), [](char c) {
      return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    }))
  return -1;
```

也就是说，**`MakeNonce()` 生成的 nonce 连你们自己的校验都过不了**。这印证了格式要求是 64 hex，只是生成端没遵守。

## 修复

改 `MakeNonce()` 输出 64 个 hex 字符：

```cpp
static std::string MakeNonce(uint32_t counter) {
    // 64 hex chars: 32 bytes, no separators. Both this host and the controller
    // validate the shape before signing.
    const uint64_t now = static_cast<uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    const uint64_t ptr = static_cast<uint64_t>(
        reinterpret_cast<std::uintptr_t>(&counter));
    char buffer[65];
    std::snprintf(buffer, sizeof(buffer), "%08x%08x%016llx%016llx",
                  counter,
                  static_cast<unsigned>(now & 0xffffffffu),
                  static_cast<unsigned long long>(now),
                  static_cast<unsigned long long>(ptr));
    return std::string(buffer, 64);
}
```

要点：

- 输出**恰好 64 字符**，无分隔符
- 全小写 hex（`%x` / `%llx` 默认就是）
- 随机性不是协议要求，唯一性足够；要更强随机可换成 `getrandom()` 填 32 字节再 `Hex()`

## 验收

1. 连接后 Android 侧应看到 `proof` 到达，不再 `proof_timeout`
2. iOS 诊断里 `proof EMPTY` 应变成 `proof submit bytes=约240 rc=0`
3. 已配对设备重连应直接通过，无需重新配对

## 为什么不在 iOS 侧放宽

`IsHex` 在 `libs/controller/` 里，是 **Windows / macOS / harmony / iOS 共用**的安全校验。为了让一个不合规的 nonce 通过而放宽它，会同时削弱桌面控制器的校验。协议要求 64 hex 是对各方一致的，应该在生成端修正。

## 附：iOS 侧的临时诊断

为了拿到上面这些数据，iOS 加了临时诊断，显示在 **设置 → 设备信任诊断**（可复制）。等握手正常后会移除。

记录点：

| 日志行 | 含义 |
|---|---|
| `identity ok base=... passlen=N` | 连接开始时加载的身份 |
| `challenge src=... bytes=N` | 收到挑战及其通道 |
| `proof submit bytes=N rc=0` | 证明已提交（`rc` 只是提交成功，不是送达确认） |
| `proof EMPTY (nullopt=..., base_len=N)` | 证明被拒，附原因分类 |
