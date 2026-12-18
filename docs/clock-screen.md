# 待机时钟屏（时间 + 日期 + 天气）部署说明

## 功能概述

在智伴机器人 1X 的屏幕上，**空闲态**（不说话时）显示时钟屏，内容包括：

- 时间（`HH:MM`）
- 日期（`YYYY年M月D日`）
- 星期（`周一` ~ `周日`）
- 天气（气温 + 天气状况，来自 wttr.in 免费接口）

复用 sair 现有的**对话字幕通道**渲染，不抢占 framebuffer，与原厂 launcher / 字幕 / 表情完全共存。

## 技术原理

- 屏幕文字由原厂 `launcher` 进程渲染；sair 通过 `send_async_msg("launcher")` 推送
  `0x233 + 事件5(字幕文本)` 让 launcher 画字（与对话字幕同一通道）。
- 新增 `clock_screen.c` 模块，空闲态每 60 秒推一次时钟文本，每 30 分钟拉一次天气。
- 仅当状态机处于 `Idle` 空闲态时刷新，对话中不打扰。

## 开关

- 启用：在设备上创建 `/var/upgrade/.clock_screen_enable`，内容为字符 `1`
  ```
  adb shell "echo -n 1 > /var/upgrade/.clock_screen_enable"
  ```
- 关闭：删除该文件即可（可逆）
  ```
  adb shell "rm -f /var/upgrade/.clock_screen_enable"
  ```

## 编译

需要 ARM 交叉编译工具链 `arm-buildroot-linux-uclibcgnueabi-gcc`
（Buildroot SDK，Linux 环境，推荐用 Docker 跑）：

```bash
cd device/assistant
# 设置 SDK 路径后编译
SDK_PATH=/path/to/toolchain ./build.sh
# 产物: device/assistant/prebuilt/sair
```

## 部署

通过控制面板（有线/无线均可）的「语音助手 → 部署/热更新」上传新的 `sair`，
或直接用 ADB：

```bash
adb push device/assistant/prebuilt/sair /var/upgrade/sair
adb shell chmod 755 /var/upgrade/sair
adb shell reboot
```

## 改动文件清单

| 文件 | 改动 |
|------|------|
| `device/assistant/include/clock_screen.h` | 新增：时钟屏模块头文件 |
| `device/assistant/src/clock_screen.c` | 新增：时钟屏实现 |
| `device/assistant/src/main.c` | 引入头文件、注册回调、主循环 tick 调用（3 处） |
| `device/assistant/build.sh` | 加入 clock_screen.o 的编译与链接 |

## 注意事项

1. **天气源为 wttr.in（HTTPS）**，因设备 http_client 仅支持 TLS，不能用明文 HTTP。
2. 天气拉取失败会自动降级为「只显示时间+日期」，30 分钟后重试，不会阻塞。
3. 时钟文本 60 秒刷新一次，分钟跳变时自动更新。
4. 屏幕字幕区域有限（约 2 行），天气文本过长时可能被截断，属正常现象。
