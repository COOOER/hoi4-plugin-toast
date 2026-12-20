hoi4_plugin_toast —— 钢铁雄心4 插件加载提示（独立 DLL）
作者：海藻怡

============================================================
一、安装
============================================================
把压缩包里的 plugins 文件夹合并到游戏目录，例如：
  ...\Hearts of Iron IV\plugins\hoi4_plugin_toast.dll
  ...\Hearts of Iron IV\plugins\hoi4_plugin_toast\config.ini
  ...\Hearts of Iron IV\plugins\hoi4_plugin_toast\loc\zh_cn.ini
  ...\Hearts of Iron IV\plugins\hoi4_plugin_toast\sound\ui_sound.wav

不需要修改 version.dll。
现有 version.dll 会自动加载 plugins\ 下的 *.dll，本插件随之载入。

============================================================
二、功能
============================================================
游戏进程启动 5 秒后，在游戏窗口右上角（窗口尚未出现时为主显示器
右上角）弹出黑底白字的插件列表，显示“实际加载成功”的插件：
  1. 枚举 plugins\*.dll
  2. 与当前进程已加载模块取交集（加载失败的 DLL 不会显示）
  3. 跳过自身 hoi4_plugin_toast.dll
  4. 按 DLL 文件名排序
  5. 淡入 3 秒 → 完整显示 8 秒 → 淡出 3 秒
     （3 秒淡入、3 秒淡出均不计入 8 秒显示时间）
  6. 渐入开始时播放 sound\ui_sound.wav（音量可在配置里调）
  7. 多条提示同一窗口内逐行向下排列，Y 随数量增加

本插件不 Hook 游戏或 ImGui，也不会主动 LoadLibrary 其他插件，
不会造成插件重复加载；更新 hoi4.exe 后一般不受影响。

============================================================
三、修改显示名称（本地化）
============================================================
编辑：
  plugins\hoi4_plugin_toast\loc\zh_cn.ini

格式（一行一个）：
  hoi4_imgui_loc.dll=ImGui 本地化插件

- 左边是 plugins 里的 DLL 文件名（大小写不敏感）
- 右边是弹窗显示的名字
- 没写条目的 DLL，直接显示 DLL 文件名
- 支持 UTF-8（带/不带 BOM）、UTF-16LE、ANSI 文本
- 以 # 或 ; 开头的是注释，支持空行

============================================================
四、配置
============================================================
编辑：
  plugins\hoi4_plugin_toast\config.ini

[toast]
sound=1                      ; 1=播放音效，0=静音
sound_file=sound\ui_sound.wav ; WAV 路径，相对 hoi4_plugin_toast 目录
volume=80                    ; 音量 0-100（软件缩放，不改系统音量）
delay_ms=5000                ; 游戏进程启动后延迟 5 秒弹出
hold_ms=8000                 ; 完整显示 8 秒
fade_in_ms=3000              ; 淡入 3 秒（不计入 hold_ms）
fade_out_ms=3000             ; 淡出 3 秒（不计入 hold_ms）
margin=24                    ; 距窗口右上角边距（96 DPI 像素）

音效说明：
- 默认播放 plugins\hoi4_plugin_toast\sound\ui_sound.wav
- 可替换成自己的 PCM WAV（支持 8/16/24/32 位）
- 文件缺失或格式不支持时回退为系统提示音
- volume 通过缩放 PCM 采样实现，不会修改 Windows 系统音量

============================================================
五、日志
============================================================
运行日志：
  plugins\hoi4_plugin_toast\hoi4_plugin_toast.log

日志会记录：
  - 读取到的本地化条目数
  - 已加载模块总数
  - 每个被显示的插件及其显示名
  - 未加载而被跳过的 plugins\*.dll
  - 弹窗坐标、尺寸和显示时间
  - 音效路径、音量、PlaySound 返回值