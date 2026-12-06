# 代码来源与依赖核查

## M1（0.1.0-m1）

蓝牙、包检查、队列、录音、WAV 和隔离测试均为本项目独立编写。没有复制原 Python 上位机、BlueZ daemon、Opus 内部实现或教材源码，也没有导入上游 Git 历史。

协议 UUID、字节、时长等用于与用户指定眼镜互通；以原 Smart-Glass main / 42c9080a8c4ccf6db3defdbb4e4b4b8f4c5b37b6 的实际接口行为为兼容性参考。编码习惯来源为用户的 embedded-linux-c-style，BlueZ/Opus API 语义来源为各自官方文档。

| 依赖 | 用途与来源 | 许可记录 |
|---|---|---|
| BlueZ 系统服务 | 通过 D-Bus 调用，不复制其实现 | 系统软件包提供；BlueZ daemon 源码 GPL-2.0-or-later |
| libdbus-1 | C 总线、消息和 FD 接口，动态链接发行版软件包 | 上游 1.14.10 COPYING 提供 AFL-2.1 或 GPL-2.0-or-later 选择，另有文件级许可 |
| libopus | 编解码公共 C API，动态链接；测试使用合成静音 | 上游 COPYING 的 BSD 三条款及专利许可说明 |
| dbus-run-session | 仅自动测试用的隔离总线 | 由发行版 dbus 软件包提供，不随源码复制 |
| glibc / pthread | Linux/POSIX 系统接口 | 由目标系统提供 |

核查依据：[D-Bus 官方 1.14.10 源码包](https://dbus.freedesktop.org/releases/dbus/dbus-1.14.10.tar.xz)中的 COPYING、[Opus COPYING](https://github.com/xiph/opus/blob/main/COPYING)、[BlueZ GATT API](https://bluez.readthedocs.io/en/latest/gatt-api/)及各已安装软件包的 copyright。实际 CI 包版本见 [验证记录](VALIDATION.md)。

本仓库不包含上述库的源码或二进制，也未擅自为上游项目或整个新项目选择许可证。未来发布带库的二进制包时，另行整理对应版本的版权、许可和分发要求。

测试地址为明确的本地管理合成地址，音频为人工静音。真实设备地址、录音、转写、声纹和凭据不提交。

---

# M0 代码来源与许可核查

日期：2026-12-01。

## 本次实现来源

M0 的 C 源文件、头文件、Makefile、测试和说明均为本次独立编写，没有复制 Smart-Glass 上位机或教材源码，没有导入原仓库历史。

编码习惯依照用户指定的 embedded-linux-c-style。技能是风格参考，不被视为上游源码的再发布授权。

当前仅使用系统 C/POSIX/Linux 接口，没有链接第三方蓝牙、编解码、图形或模型库。系统库由目标系统提供。

## 上游核查范围与结论

对 Smart-Glass 基线 main / 42c9080a8c4ccf6db3defdbb4e4b4b8f4c5b37b6 的根目录列表进行了核查，未见 LICENSE 或 COPYING 项目级文件。

这是限定范围的文件检查，不是对整个仓库及所有嵌套组件的完整许可审计。第三方库各自的许可证或 desktop-app 的依赖说明不能被自动当成整个上位机的复制授权。

M0 的处理方式：独立实现基础工程，暂不准入上游源码复用。后续如需复制或改编具体文件，再明确该部分的许可或作者授权并记录来源。当前没有擅自为整个项目选择覆盖上游代码的许可证。

## 后续依赖

M1 的 BlueZ D-Bus/libdbus-1、libopus，以及 M3 的 FreeType/ALSA，在实际加入依赖时记录版本、许可证及使用方式；本阶段尚未链接这些库。

## 公开数据

不提交实际录音、转写、声纹、设备地址、凭据、私人路径或原始诊断日志。测试只在临时目录创建自用标记文件，M0 检查程序本身不写入检查路径。
