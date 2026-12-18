# Tab5 语音日程助手（第一版）

这是 Jason 的 M5Stack Tab5 语音日程助手第一版。程序用 Arduino 编写，开发板选 `M5Tab5`，库用 `M5Unified` 和 `M5GFX`。

第一版这样做：

- 在屏幕上点“录音”，用板载麦克风录下中文或英文。
- 录音保存后，在触摸屏上确认日期、时间、标题和提前提醒的分钟数。
- 日程和录音保存在 Tab5 内部 Flash。不需要 microSD 卡。
- 到了提前时间后，屏幕显示该条目，扬声器发出提示音。可以回放当时的录音。
- 可以修改、删除，或关闭这一次提醒。
- 时钟必须能手动设置。Wi-Fi 对时是可选的；没网或对时失败时，本地提醒仍然可用。
- 第一版用 USB 供电即可。这台机器有没有电池目前还不知道，不影响第一版。

这一版不做这些事：

- 不做语音转文字，也不接云端语音服务。
- 不同步 Apple 日历。
- 不依赖语音合成。提醒靠屏幕、提示音和原录音回放。
- 录音和扬声器播放不能同时进行。程序会先停一边，再开另一边。

**真机测试必须在 Jason 自己的电脑上完成。** 写这份代码的云端电脑看不到他的 Tab5，也没有烧录或点亮过这块板。下面的步骤是给他在自己电脑上操作的。

## 准备

1. 安装 [Arduino IDE 2.x](https://docs.m5stack.com/zh_CN/arduino/arduino_ide)。
2. 按 [Arduino 板管理](https://docs.m5stack.com/zh_CN/arduino/arduino_board) 添加 M5Stack 开发板地址：

```text
https://static-cdn.m5stack.com/resource/arduino/package_m5stack_index.json
```

中国网络如果下载慢，可改用：

```text
https://static-cdn.m5stack.com/resource/arduino/package_m5stack_index_cn.json
```

3. 在开发板管理器中安装 **M5Stack**，版本建议 **3.2.2 或更新**。本仓库编译时用的是 **3.3.10**。Tab5 的 RTC 例程要求板管理至少 3.2.2。
4. 按 [Arduino 库管理](https://docs.m5stack.com/zh_CN/arduino/arduino_library) 安装：
   - `M5Unified`：**至少 0.2.23**，建议用当前库管理器里的新版本。本仓库编译时用的是 **0.3.1**。
   - `M5GFX`：**至少 0.2.30**，建议同步更新。本仓库编译时用的是 **0.3.1**。
   - 安装时如果提示依赖库，选择全部安装。

Tab5 屏幕驱动有几代。官方要求较新的 M5Unified 和 M5GFX，才能兼容这些屏幕。机器背面贴纸可以核对型号。说明见 [Tab5 产品文档](https://docs.m5stack.com/zh_CN/core/Tab5) 和 [Arduino 编译与烧录](https://docs.m5stack.com/zh_CN/arduino/m5tab5/program)。

中文显示使用 M5GFX 的 `efontCN` 字体，同一套字体也能显示英文。

## 打开并烧录

1. 用 Arduino IDE 打开本仓库里的草图：

```text
Tab5VoiceSchedule/Tab5VoiceSchedule.ino
```

文件夹名必须和 `.ino` 文件名相同。同目录下的 `.h` / `.cpp` 会一起编译，不要只拷贝一个 `.ino`。

2. 菜单 **工具** 中确认：
   - 开发板：`M5Tab5`
   - PSRAM：`Enabled`
   - Partition Scheme：`Default (2 x 6.5 MB app, 3.6 MB SPIFFS)`
   - 其余选项先保持默认。若编译或烧录失败，再对照官方烧录页检查 USB 模式和端口。
3. 用 USB Type-C 把 Tab5 接到电脑。设备要先开机。关机状态下不能充电。
4. 进入下载模式：长按电源键约 2 秒，内部绿色 LED 快闪后松开。
5. 在 Arduino IDE 里选中对应端口，点上传。
6. 第一次启动如果屏幕停一会儿，先等大约 30 秒。Tab5 的 Wi-Fi 由 ESP32-C6 负责，首次可能需要更新协处理器固件。这不影响之后的离线使用。

烧录会覆盖出厂演示固件。若要回到出厂界面，见 [恢复出厂固件](https://docs.m5stack.com/zh_CN/guide/tab5/restore_factory)。

### 命令行编译（可选）

如果不用图形界面，也可以用 `arduino-cli`。先安装与上面相同的开发板包和库，然后：

```bash
arduino-cli compile --fqbn m5stack:esp32:m5stack_tab5:PSRAM=enabled,PartitionScheme=default Tab5VoiceSchedule
```

烧录时把端口换成自己电脑上的端口，例如：

```bash
arduino-cli upload -p /dev/ttyACM0 --fqbn m5stack:esp32:m5stack_tab5:PSRAM=enabled,PartitionScheme=default Tab5VoiceSchedule
```

Windows 上的端口通常是 `COM` 开头。仍然要先让 Tab5 进入下载模式。

本仓库在云端电脑上用 M5Stack 板管理 3.3.10、M5Unified 0.3.1、M5GFX 0.3.1 编译通过。这只说明代码能编过，不代表已经在 Tab5 上跑过。

## 第一次使用

1. 开机后如果时钟还没设过，会先进入“设时 Clock”。
2. 用加减按钮调好年、月、日、时、分，点“保存时钟 Save”。没有这一步，程序不会开始录音，因为提醒要对准真实时间。
3. 回到日程页。点“录音 Record”，说一句中文或英文，例如“明天下午三点看牙医”或 `Call the clinic Friday at 10`。最长约 8 秒，也可提前点“停止 Stop”。
4. 录音结束后进入确认页。改日期、时间、标题、提前提醒分钟数。标题可以点进去输入：中文用拼音，英文直接打字母。也可以点常用短语。
5. 需要时点“回放 Replay”听刚才的录音。确认后点“保存 Save”。
6. 日程页列出今天和之后的条目，以及还没关闭的过期未提醒项。点一条可以回放、修改或删除。
7. 把某一条的时间设在几分钟之后，提前提醒选 0 或 5 分钟。到点后屏幕变红并响铃。可以回放原录音、修改，或点“关闭 Dismiss”。

中文和英文标题都按原文显示。界面按钮同时写中文和英文。

## 时钟和网络

- 手动设时是必须会用的。入口在日程页的“设时 Clock”。
- “网络 Wi-Fi”可以不填。不填、连不上、或对时超时，都不会挡住本地提醒。
- 若要可选对时：填写 Wi-Fi 名称和密码，保存后点“立即对时”。时区在设时页调整，只影响网络对时。默认 UTC+8。
- 网络对时成功后会写入板载 RTC。之后即使断开 Wi-Fi，提醒仍按 RTC 走。

## 存储

- 日程文字和录音写在内部 Flash 的 LittleFS 区域。默认分区大约有 3.6 MB 给文件系统。
- 第一版最多保存 10 条，每条录音最长约 8 秒。空间不够时，保存会提示失败。
- 不需要插入 microSD 卡。卡槽可以空着。
- 重启或断电后再开机，已保存的条目应还在。RTC 有超级电容，断电后通常还能走一段时间；若开机后日期明显不对，重新手动设时。

## 建议在真机上按这个顺序检查

这些步骤只能在 Jason 的电脑和 Tab5 上做：

1. 烧录成功，屏幕能同时显示中文和英文。
2. 触摸按钮能点中。
3. 分别录一条中文和一条英文，都能用扬声器回放。确认录音时不会同时播放。
4. 两条都确认时间后保存，重启 Tab5，条目还在。
5. 把提醒时间设在几分钟之后，到点时屏幕和扬声器都提醒。中文、英文各试一条。回放原录音，然后关闭提醒。
6. 改一条的时间，再删掉一条。
7. 拔掉网络，只靠手动时钟，确认提醒仍然会响。
8. 若手头有 Wi-Fi，再试一次可选对时。对时失败时，设备应继续停在离线可用状态。

## 已知限制

- 没有自动听写。说完之后必须在屏幕上确认时间和标题。
- 拼音输入是常用字表，不是完整输入法。生僻字可能打不出来，可改用英文标题。
- 提醒时设备需要保持开机。休眠唤醒不在第一版。
- 标准版 Tab5 不带电池。若这台是标准版，离开 USB 后无法继续提醒。是否带电池要看机器本身，第一版先插着 USB 用。
- Apple 日历同步留到第一版可用之后。
