# RestCue for Win顺（`erkundensie.restcue`）

将轻量 Windows 休息提醒工具 [RestCue](https://github.com/ErkundenSie/RestCue) 完整移植为 **Win顺（WinShun）原生 C++ 常驻插件**，保留原版柔和青绿透明进度圆环、多屏渐变遮罩与独立卡片设置窗，同时深度接入 Win顺 搜索框、托盘子菜单、设置卡片和生命周期管理。

## 功能亮点

- **高度还原原版 RestCue 体验**：
  - 多显示器全屏深青渐变遮罩，浓度（10%–95%）仅影响背景而不降低倒计时与圆环清晰度。
  - 每像素 Alpha 透明青绿渐变进度圆环、大字号倒计时、结束前温和眨眼提示（“休息一下，看看远处” → “眨眨眼，准备继续吧”）。
  - 完整保留原版淡奶油底 + 青绿卡片设置窗口（点击插件卡片「设置」、托盘菜单「打开设置」或搜索框执行「打开 RestCue 设置窗口」即可唤出），关闭后立即销毁释放内存，不影响后台继续计时。
  - 普通模式下右键单击休息浮窗退出本次休息；开启「强制休息」后不可暂停或跳过。
  - 睡眠恢复自动重计工作周期、显示器热插拔自动适配、Per-Monitor DPI v2 清晰显示。
  - 不挂键盘钩子、不拦截按键、不主动联网、不需要管理员权限。
- **深度融入 Win顺**：
  - **搜索框快捷操作**：输入 `rest`、`restcue` 或 `休息提醒` 实时查看倒计时，回车即可「立即休息 / 打开设置窗口 / 暂停或继续 / 跳过休息 / 重新计时」；支持收藏常用动作。
  - **托盘子菜单**：右键 Win顺 托盘图标 → **RestCue 休息提醒** 直接查看剩余时间并快捷操作，不再多占一个独立托盘图标。
  - **双向配置同步**：在 Win顺 的「设置 › 插件 › RestCue」或原版独立设置窗口修改参数都会自动同步并由 Win顺 持久化。
  - **超低内存占用**：纯 C++17 + Win32 + 按需加载 GDI+，工作待机阶段无独立窗口与离屏位图常驻，结合空闲工作集回收，待机内存低于独立版。

## 关键字与使用示例

| 输入 | 效果 |
| --- | --- |
| `rest ` 或 `restcue ` 或 `休息提醒 ` | 显示实时倒计时与全部快捷操作（每秒自动刷新） |
| `rest 设置` / `rest settings` | 筛选并回车打开原版 RestCue 设置窗口 |
| `rest 立即` / `rest now` | 立即进入多屏休息遮罩与圆环倒计时 |
| `rest 暂停` / `rest 继续` | 暂停或恢复计时（暂停休息时会立即隐藏遮罩） |
| `rest 跳过` | 休息中且未开启强制休息时跳过本次休息 |
| `rest 重置` / `rest restart` | 从现在起重新开始一轮专注计时 |

## 依赖、权限与数据位置

- **运行依赖**：Windows 10 / 11 x64，Win顺 `>= 0.55.0`。插件为静态链接 CRT 的单可执行文件 `RestCuePlugin.exe`，无 Python / Qt / .NET 外部依赖。
- **权限声明**：仅申请最小权限 `["ui"]`，用于绘制多屏休息遮罩、透明进度圆环与原版 RestCue 设置窗口；不申请网络、进程启动、文件系统写入或管理员提权。
- **数据位置**：全部设置项（`workMinutes`、`restSeconds`、`opacity`、`forceRest`）由 Win顺 统一保存在 `WinShun.ini` 的 `[Plugin.erkundensie.restcue]` 节下（随 Win顺 云备份同步），不写入注册表自启项，也不在插件目录残留临时文件。
- **失败与异常处理**：
  - 无效数字输入时在设置窗口弹窗提示有效范围（专注 1–1440 分钟、休息 1 秒–120 分钟、遮罩 10%–95%），不覆盖原有有效配置；来自宿主的异常配置值会自动裁剪到合法区间。
  - 未匹配任何操作关键字时返回明确的空状态提示行，不报错、不伪造结果。
  - 系统休眠恢复后自动开启新一轮工作周期，不补发过期遮罩；插件退出或禁用时立即销毁全部遮罩并释放资源。

## 本地构建与安装

### 构建并运行测试

在 Windows 上安装 Visual Studio Build Tools（含 C++ 桌面开发）或 MinGW-w64 / Zig 后，直接运行：

```bat
build.bat
```

脚本会自动编译 `RestCuePlugin.exe`、运行 `timer_tests`、`overlay_tests` 和 `protocol_tests`（真实 JSON-RPC 管道往返测试），并在 `dist\erkundensie.restcue\` 生成可直接安装的插件包（仅包含 `plugin.json`、`RestCuePlugin.exe`、`icon.png`、`README.md`）。

### 安装到 Win顺

- **方式一（界面安装）**：在 Win顺 打开 **设置 › 插件 › 开发者**，选择目录 `dist\erkundensie.restcue` 安装并在插件列表启用。
- **方式二（命令行安装，需先在 设置 › AI 助手 开启命令行连接）**：

```powershell
ws plugin install dist\erkundensie.restcue
ws plugin enable erkundensie.restcue
ws plugin list --json
```

## 许可证

MIT
