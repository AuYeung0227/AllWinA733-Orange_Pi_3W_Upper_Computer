# 香橙派统一验收

M4 版本包含 M0 到 M3 的功能。先在项目目录切换到同一个版本，再编译各个入口。已有本地源码修改时先保存修改。

```bash
git fetch origin
git switch --detach origin/codex/milestone-builds
make -j2
make -j2 check check-screen check-analysis
./build/smartglass_upper --version
```

基础接收依赖 `libdbus-1-dev` 和 `libopus-dev`。显示和播放增加 `libdrm-dev`、`libfreetype-dev`、`fonts-wqy-zenhei` 和 `libasound2-dev`。普通接收和屏幕程序可以独立运行，语音模型见 [M4 分析说明](ANALYSIS.md)。完整安装命令见 [部署指南](../DEPLOYMENT.md)。

## 1. 基础环境和蓝牙录音

```bash
./build/smartglass_upper --check --storage-path=.
./build/smartglass_upper --scan --seconds=20
```

记录系统架构、可用空间和扫描结果。找到自己的设备后，把扫描地址填到终端变量 `GLASS_ADDRESS` 中。已经绑定另一台设备的 OMI 眼镜需先让原客户端释放绑定。首次绑定和允许采集按 [部署指南](../DEPLOYMENT.md) 明确选择。

```bash
./build/smartglass_upper --connect="$GLASS_ADDRESS" --record-dir=Recordings \
  --segment-seconds=300 --min-free-mib=256
```

连接后先确认编码和实际 MTU。输入 `start`，说一句测试语，再输入 `stop`。等片段收尾后输入 `quit`。核对 `audio.wav`、`audio.packets`、`metadata.json` 和试听结果。短录通过后，检查长录换卷、包序异常、断线及重新连接。用这个 300 秒的换卷设置，可直接把单卷交给 M4。

## 2. 恢复和开机接收

在测试用录音目录里中断一个正在写入的接收进程，再执行 `./build/smartglass_upper --recover --record-dir=测试目录 --min-free-mib=256`。核对恢复文件长度、源文件留存、重复运行是否覆盖。真实断电验收需单独记录介质和恢复结果。

需要开机后台接收时，按 [M2 说明](M2.md) 选择启用用户服务。记录首次启用、重启后的运行状态和实际归档目录。界面启动连接前先退出其他正在接收同一副眼镜的程序。

## 3. 屏幕、触摸和播放

接好 HDMI。触摸屏有独立 USB 数据线时也一并接入。

```bash
./build/smartglass_screen --check --drm=/dev/dri/card0
./build/smartglass_screen --pattern --drm=/dev/dri/card0
./build/smartglass_screen --panel --drm=/dev/dri/card0 --eye="$GLASS_ADDRESS" --record-dir=Recordings
```

确认屏上模式为 1024×600，然后验证列表、连接、开始、停止、回放和退出。识别触摸节点后，在面板命令中增加 `--touch=/dev/input/eventN`，把 `eventN` 替换成系统报告的实际节点。没有触摸时可按部署指南用终端控制。

本次实测的 Armbian 控制台已经启用 HDMI。遇到 DRM 提示输出正在使用时，在此镜像上按[实屏启动步骤](../DEPLOYMENT.md#6-检查显示接口)使用 `--panel --fb=/dev/fb0`。轻点一条录音，分别核对触摸事件、播放设备状态和现场听感。

## 4. 离线转写和说话人区分

按 [M4 分析说明](ANALYSIS.md) 准备本地模型。用刚保存的短 WAV 生成新的 `analysis.json`，核对时间范围、文字、说话人标签和 `unknown`。再用交替、重叠与背景噪声样本记录准确度、运行时间、峰值内存及分析是否影响收音。说话人编号在每份录音内重新分配。

## 空间使用

16 kHz 单声道 PCM WAV 每小时约 115.2 MB。原始通知归档还会占用额外空间，实际用量取决于帧大小。`--min-free-mib` 保留文件系统余量，达到阈值时会拒绝新增写入并保留已有录音。它不限制已有归档总量。模型按需单独部署，验收时只需切换所选版本。
