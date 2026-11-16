"""Make a portable zip of the built app for another Windows PC.

    python scripts/package.py            # -> dist/AIForMusic-portable-YYYYMMDD.zip

Contents (folder "AI for Music/"): app/ (exe + ui), Start Music.vbs, Examples/,
ai/ (MCP server, optional) and 使用说明.txt. No build tools, caches or
machine-specific settings (.runtime, plugin list, audio device) are included,
so the other PC starts fresh and scans its own plugins.
"""
from __future__ import annotations

import datetime as dt
import hashlib
import sys
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
TOP = "AI for Music"
AI_FILES = ["mcp_server.py", "client.py", "tool_models.py", "requirements.txt", "README.md"]

README = """AI for Music · 便携版
===================

【运行要求】
- Windows 10 (21H2 及以上) 或 Windows 11，64 位。
- 不需要安装 Visual C++ 运行库。界面依赖系统自带的 Microsoft Edge WebView2 运行时：
  Windows 11 自带；如果打开后窗口是白屏或提示缺少 WebView2，到微软官网搜索
  “WebView2 Runtime” 下载 Evergreen 版安装即可。

【开始使用】
1. 把整个 “AI for Music” 文件夹解压到任意位置（例如 D:\\AI for Music）。
   路径里可以有中文，但不要放在 C:\\Program Files 这类需要管理员权限的目录。
2. 双击 “Start Music.vbs” 启动。也可以直接打开 app\\AIForMusic.exe，或把它固定到
   任务栏 / 发送到桌面快捷方式，效果完全相同（同一份工程和设置）。
   程序已经开着时再次启动，只会把已打开的窗口切到前面；用它打开 .aimusic 工程
   文件，会在已打开的窗口里切换到那个工程（当前工程会先自动保存）。
3. 第一次启动后：
   - 点右下角的音频设备，选择你的耳机 / 音箱，点“播放测试音”确认有声音。
   - 点左侧浏览器底部的“扫描插件”，扫描这台电脑上的 VST3 插件。
4. 文件 → 打开工程，打开 Examples 里的示例（《霓虹雨》《冷城》）。

【关于插件】
- 示例工程用到了 Serum、FabFilter（Twin 3 / Pro-R 2 / Timeless 3 / Saturn 2 / Pro-L 2 /
  Pro-Q 3）和 Neural DSP Archetype（Plini / Cory Wong）。这些是第三方付费插件，
  需要在这台电脑上自己安装并激活，软件不包含它们。
- 没装的插件在工程里会显示为“缺失”，对应轨道没有声音，其余部分照常可用。
- 内置的 4OSC 合成器、鼓组采样器、EQ、压缩、混响、延迟、合唱不需要额外安装。

【AI 接入（可选）】
ai 文件夹是 MCP 服务端，让 Claude 等 AI 直接操作工程。需要 Python 3.10+：
    pip install -r ai\\requirements.txt
配置方法见 ai\\README.md。

【更新】
以后有新版本，用新的压缩包整体覆盖 app 文件夹即可；工程文件和设置不受影响。
"""


def main():
    exe = ROOT / "app" / "AIForMusic.exe"
    if not exe.exists() or not (ROOT / "app" / "ui" / "index.html").exists():
        sys.exit("app/ is not built yet: run scripts/build.ps1 first")
    out_dir = ROOT / "dist"
    out_dir.mkdir(exist_ok=True)
    zip_path = out_dir / f"AIForMusic-portable-{dt.date.today():%Y%m%d}.zip"

    entries: list[tuple[Path, str]] = []
    for p in sorted((ROOT / "app").rglob("*")):
        if p.is_file():
            entries.append((p, f"{TOP}/app/{p.relative_to(ROOT / 'app').as_posix()}"))
    entries.append((ROOT / "Start Music.vbs", f"{TOP}/Start Music.vbs"))
    for p in sorted((ROOT / "Examples").rglob("*")):
        rel = p.relative_to(ROOT / "Examples")
        if p.is_file() and not any(part.startswith("render-") for part in rel.parts) and p.suffix != ".tmp":
            entries.append((p, f"{TOP}/Examples/{rel.as_posix()}"))
    for name in AI_FILES:
        if (ROOT / "ai" / name).exists():
            entries.append((ROOT / "ai" / name, f"{TOP}/ai/{name}"))

    with zipfile.ZipFile(zip_path, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as z:
        for src, arc in entries:
            # .wav compresses poorly; store it to keep packing fast
            z.write(src, arc, compress_type=zipfile.ZIP_STORED if src.suffix.lower() == ".wav" else zipfile.ZIP_DEFLATED)
        z.writestr(f"{TOP}/使用说明.txt", README.encode("utf-8-sig"))

    digest = hashlib.sha256(zip_path.read_bytes()).hexdigest()
    (zip_path.with_suffix(".sha256.txt")).write_text(f"{digest}  {zip_path.name}\n", encoding="utf-8")
    print(f"{zip_path}  {zip_path.stat().st_size / 1e6:.1f} MB  {len(entries) + 1} files\nsha256 {digest}")


if __name__ == "__main__":
    main()
