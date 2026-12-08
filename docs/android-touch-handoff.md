# 安卓被控端触摸坐标问题（交接）

**给 Android host 的维护者**。这是 iOS 侧排查后的结论，修复已在 `RootHostDaemon.java`，但需要你确认并重新构建 host。

## 现象

iOS 控制端连接 Android 被控端时，**只有屏幕前约 75% 的区域能点到**，右侧和下方的触摸都落在偏内的位置。

## 已验证：iOS 侧没有问题

iOS 端实测几何（设备上打点读出）：

```
bounds = 390 x 844      触摸层尺寸
rect   = (5,0 380x844)  视频按比例适配后的矩形，完整覆盖屏幕
video  = 1440 x 3200    远端面板分辨率
scale  = 1.00
```

`rect` 完整铺满 `bounds`，归一化坐标是从正确的矩形算出来的。发送的是标准化 `0..1` 值（`CrossDeskRTCBridge.mm` 的 `sendTouchContacts`），协议与桥接层不需要改。

## 根因：注入器不知道真实面板尺寸

`HostInjector` 把归一化坐标转成像素：

```java
coord.x = nx * (screenWidth - 1);
coord.y = ny * (screenHeight - 1);
```

而它的初值是写死的：

```java
private int screenWidth = 1080;
private int screenHeight = 2400;
```

唯一能更新它们的入口是 `dispatch()` 里的：

```java
JSONObject screen = action.optJSONObject("screen");
if (screen != null) {
    screenWidth = screen.optInt("w", screenWidth);
    screenHeight = screen.optInt("h", screenHeight);
    return;
}
```

**但全仓库没有任何代码发送过这条 `{"screen":...}` 消息。** 所以注入器始终用 `1080x2400`。

在 `1440x3200` 的面板上：

```
1080 / 1440 = 0.75   ← 只有前 75% 可达
```

实测约 `1000/1400 ≈ 0.714`，与 0.75 的差异来自估算取整。

## 修复

`RootHostDaemon.startCapture()` 已经通过 `getRealSize()` 拿到真实面板尺寸（存进 `panel[]`）。在同一处把它推给注入器：

```java
int injectWidth = landscape ? size.y : size.x;
int injectHeight = landscape ? size.x : size.y;
injector.inject("{\"screen\":{\"w\":" + injectWidth + ",\"h\":" + injectHeight + "}}");
```

要点：

- 用**当前方向**的宽高。注入的 `MotionEvent` 在那个坐标系里，横屏时宽高要交换。
- `startCapture()` 在旋转后会重新执行，所以旋转后会自动重发。

## 验收

1. `1440x3200` 设备上，点屏幕最右边 → 命中右边
2. 点最下方 → 命中下方
3. 旋转一次再点四角，仍然准确
4. 多点触控（两指缩放）位置同样正确

## 备注

这份文档对应的修复提交在 `feat/all-enhancements` 分支上，提交信息里也写了同样的内容。如果与你的重构成冲突，以你的版本为准，只需保证「注入前把当前方向的真实面板尺寸告诉 `HostInjector`」这件事成立。
