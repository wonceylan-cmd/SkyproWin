# SkyproWin MCP 接入说明（反重力 Antigravity & Muse）

## 1. 已接入的反重力 MCP 配置
已写入 `C:\Users\27281\.gemini\config\mcp_config.json`（重启或重载反重力 MCP 后自动生效）：

```json
{
  "mcpServers": {
    "skypro-win": {
      "command": "C:\\Users\\27281\\.gemini\\antigravity\\scratch\\muse-agent-bridge\\.venv\\Scripts\\python.exe",
      "args": [
        "C:\\Users\\27281\\.gemini\\antigravity\\scratch\\SkyproWin\\mcp\\skypro_win_mcp.py"
      ]
    }
  }
}
```

## 2. 暴露的 MCP 工具
- `skypro_status`：查看驱动直连状态、当前用户权限、ControlPipe 状态、屏幕虚拟分辨率与 DWM 镜像支持。
- `skypro_move(x, y)`：内核虚拟 HID 绝对坐标移动（`INJECTED=0`）。
- `skypro_click(x, y, button="left", double=false)`：内核虚拟 HID 点击/双击。
- `skypro_drag(x1, y1, x2, y2, button="left", steps=12)`：内核虚拟 HID 拖拽。
- `skypro_scroll(x, y, wheel, pan)`：内核虚拟 HID 垂直/水平滚轮。
- `skypro_key(keys, hold_ms=30)`：内核虚拟 HID 按键与组合键（如 `ctrl+c`、`alt+tab`、`enter`、`f5`）。
- `skypro_type(text)`：写入剪贴板并用虚拟 HID 发送 `Ctrl+V`（中文/Emoji 也可绕开 `LLKHF_INJECTED`）。
- `skypro_reset()`：紧急释放所有按住的虚拟按键与鼠标键。
- `skypro_list_windows(limit=40)`：枚举桌面可见顶层窗口并识别 `WDA_EXCLUDEFROMCAPTURE`。
- `skypro_screenshot(hwnd=0, output_path="")`：零依赖截取全屏或指定窗口为 PNG。
- `skypro_control(cmd, mode, enabled)`：通过当前用户专属命名管道控制 `SkyproWinApp` / `SkyproWinCore`。

## 3. 双模工作方式（权限说明）
- **零后台直连模式**：当宿主进程（如反重力）以**管理员身份**运行时，MCP 直连 `\\.\SkyproVHID`，**完全不需要打开 `SkyproWinApp.exe` 托盘后台**。
- **非提权管道桥接模式**：当宿主进程以普通用户运行时，`skypro-win` 会自动通过受当前用户 SID 保护的 `ControlPipe` 把 `hid_abs`/`hid_key` 请求转发给后台运行的 `SkyproWinApp.exe` 或 `SkyproWinCore.exe`。

## 4. 给 Meta Muse 的接入提示
1. Meta Muse 桌面版（`Facebook.Muse`）当前未提供本地 `mcp_config.json`，已通过你现有的 **`muse-agent-bridge`** 登记 `"SkyproWin"` 工作区别名（`workspaces.json`）。
2. 在 Muse 中直接让它通过 `muse-agent-bridge` 派发任务给 `engine: "agy"`（反重力）即可调用 `skypro-win` MCP 工具；若 Muse 自带的 Computer Use（`Cua.AgentCursorOverlay`）直接操作本机桌面，则保持 `SkyproWinApp.exe` 开启保护即可全局拦截转成虚拟 HID。
