# hoi4-plugin-toast

《钢铁雄心4》（Hearts of Iron IV）**插件加载提示**（独立 DLL）。

作者：**海藻怡**

本插件放在游戏目录的 `plugins\` 下，由现有的 `version.dll` 代理加载器自动载入。它不会修改 `version.dll`，也不 Hook 游戏或 ImGui；只扫描 `plugins\*.dll` 并与当前进程已加载模块比对，在游戏启动后弹出黑底白字的插件列表，告诉你哪些插件真的加载成功。

## 功能

- 扫描 `plugins\*.dll`，只显示**实际加载成功**的插件（加载失败的 DLL 不会显示）
- 自动跳过自身 `hoi4_plugin_toast.dll`
- 读取 `plugins\hoi4_plugin_toast\loc\zh_cn.ini` 显示中文名称；没有条目的 DLL 直接显示 DLL 文件名
- 右上角黑底白字竖排显示，窗口 Y 随 DLL 数量增加
- 启动后延迟 5 秒弹出：淡入 3 秒 → 完整显示 8 秒 → 淡出 3 秒（渐入/渐出不计入 8 秒）
- 渐入开始时播放 `sound\ui_sound.wav`，音量可在 `config.ini` 里设置（软件缩放 PCM，不改 Windows 系统音量）
- 运行日志写入 `plugins\hoi4_plugin_toast\hoi4_plugin_toast.log`
- 导出统一自检接口 `Hoi4Plugin_GetStatus`，供 `hoi4_plugin_doctor` 读取状态

## 安装

把 `release\plugins` 合并到游戏根目录：

```text
<游戏目录>\
└─ plugins\
   ├─ hoi4_plugin_toast.dll
   └─ hoi4_plugin_toast\
      ├─ config.ini
      ├─ loc\
      │  └─ zh_cn.ini
      └─ sound\
         └─ ui_sound.wav   （可选，自定义 PCM WAV）
```

前置条件：游戏根目录已有 `version.dll` 代理加载器（例如钢4性能插件的 `version.dll`）。本仓库不包含 `version.dll`。

## 配置

编辑 `plugins\hoi4_plugin_toast\config.ini`：

```ini
[toast]
sound=1
sound_file=sound\ui_sound.wav
volume=80
delay_ms=5000
hold_ms=8000
fade_in_ms=3000
fade_out_ms=3000
margin=24
```

- `sound`：`1` 播放音效，`0` 静音
- `sound_file`：WAV 路径，相对 `plugins\hoi4_plugin_toast\`，也可写绝对路径
- `volume`：`0-100`，100 为 WAV 原始音量
- `delay_ms`：游戏进程启动后延迟多少毫秒弹出
- `hold_ms`：完整显示时间；`fade_in_ms` / `fade_out_ms` 不计入其中
- `margin`：距右上角边距（96 DPI 下的像素，自动随 DPI 缩放）

### 音效说明

- 支持 8/16/24/32 位 PCM WAV
- 文件缺失或格式不支持时回退为系统提示音
- 音量通过缩放 PCM 采样实现，不会修改 Windows 系统音量
- 仓库不附带用户自定义的 `ui_sound.wav`，可替换成自己的 WAV

## 本地化

编辑 `plugins\hoi4_plugin_toast\loc\zh_cn.ini`：

```ini
hoi4_console_loc.dll=控制台本地化
hoi4_imgui_loc.dll=ImGui 本地化插件
```

- 左边是 DLL 文件名（大小写不敏感），右边是显示名称
- 没写条目的 DLL 直接显示 DLL 文件名
- 支持 UTF-8（带/不带 BOM）、UTF-16LE、ANSI
- `#` 或 `;` 开头为注释

## 日志

```text
plugins\hoi4_plugin_toast\hoi4_plugin_toast.log
```

记录读取到的本地化条目、已加载插件列表、被跳过的未加载 DLL、弹窗坐标/尺寸和音效播放结果。

## 兼容性与注意

- 不改 `version.dll`，不主动 `LoadLibrary` 其他插件，不会重复加载插件
- 与 `hoi4-plugin-doctor` 同目录共存：toast 在启动约 5 秒提示加载列表，doctor 在约 19.5 秒做健康检查
- 如果游戏处于独占全屏，普通置顶窗口可能被游戏画面遮挡；遇到看不到弹窗时可改用无边框窗口

## 自检导出规范

```c
__declspec(dllexport) int __cdecl Hoi4Plugin_GetStatus(char *buf, int cap);
```

返回值：`0=OK`、`1=WARN`、`2=FAIL`；`buf` 返回 UTF-8 描述。没有该导出的插件仍可通过日志被 doctor 体检。

## 从源码构建

需要 Zig（提供 `ziglang` 的 Windows 交叉编译器）：

```bash
python3 -m ziglang cc -target x86_64-windows-gnu -shared -O2 \
  -o release/plugins/hoi4_plugin_toast.dll src/hoi4_plugin_toast.c \
  -luser32 -lgdi32 -lwinmm
```

## 目录结构

```text
hoi4-plugin-toast/
├─ src/hoi4_plugin_toast.c
├─ release/
│  ├─ README.txt
│  └─ plugins/
│     ├─ hoi4_plugin_toast.dll
│     └─ hoi4_plugin_toast/
│        ├─ config.ini
│        └─ loc/zh_cn.ini
├─ LICENSE
└─ README.md
```

## 许可证

MIT License（见 [LICENSE](LICENSE)）。
