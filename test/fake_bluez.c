#include <assert.h> /* 仅在隔离测试服务中使用断言。 */
#include <fcntl.h> /* 创建测试就绪文件。 */
#include <signal.h> /* shell 在用例结束后终止测试服务。 */
#include <stdint.h> /* 测试通知字节。 */
#include <stdio.h> /* 就绪文件和受控测试诊断。 */
#include <stdlib.h> /* 进程退出码。 */
#include <string.h> /* 模拟方法和路径匹配。 */
#include <sys/socket.h> /* 通过真实 Unix FD 测试 AcquireNotify。 */
#include <unistd.h> /* 测试进程的 FD 生命周期。 */
#include <dbus/dbus.h> /* 使用真实 D-Bus 编解码与 FD 传递。 */
#include <opus/opus.h> /* 生成合成音频，不涉及用户录音。 */
#include "protocol.h" /* 只共享公开协议标识，响应由测试独立构造。 */

#define BASE "/org/bluez/hci0" /* 隔离总线中的虚拟控制器。 */
#define DEV BASE "/dev_02_00_00_00_00_01" /* 明确的本地管理测试地址。 */
#define SVC DEV "/service0001" /* 测试服务对象路径。 */
#define AUDIO SVC "/char0001" /* 测试音频特征路径。 */
#define CODEC SVC "/char0002" /* 测试编码特征路径。 */
#define CONTROL SVC "/char0003" /* 测试控制特征路径。 */
#define SYNC SVC "/char0004" /* 测试 OMI 加密特征路径。 */

/* 作用  把模拟 BlueZ 对象的一个属性加入 D-Bus 字典。
 * 输入  字典迭代器、属性名、类型、签名和值。
 * 输出  推进迭代器并写入属性，无返回值。 */
static void add_property(DBusMessageIter *props, const char *name, int type, const char *signature, const void *value)
{
    DBusMessageIter entry, variant; /* 构造标准 sv 字典项。 */

    assert(dbus_message_iter_open_container(props, DBUS_TYPE_DICT_ENTRY, NULL, &entry)); /* 打开属性。 */
    assert(dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &name)); /* 写入属性名。 */
    assert(dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, signature, &variant)); /* 按真实类型封装值。 */
    assert(dbus_message_iter_append_basic(&variant, type, value)); /* 写入一个基本类型值。 */
    assert(dbus_message_iter_close_container(&entry, &variant)); /* 完成 variant。 */
    assert(dbus_message_iter_close_container(props, &entry)); /* 完成字典项。 */
}

/* 作用  为测试客户端构造 GetManagedObjects 的响应。
 * 输入  请求消息、模拟场景及连接标志。
 * 输出  返回新建的应答消息，由发送方释放。 */
static DBusMessage *managed(DBusMessage *request, const char *mode, int connected)
{
    DBusMessage *reply = dbus_message_new_method_return(request); /* 创建真实方法回复。 */
    DBusMessageIter root, objects, object, interfaces, iface, props; /* 完整 ObjectManager 签名层级。 */
    const char *paths[] = {BASE, DEV, SVC, AUDIO, CODEC, CONTROL, SYNC}; /* OMI 模式额外公开一个特征。 */
    const char *types[] = {"org.bluez.Adapter1", "org.bluez.Device1", "org.bluez.GattService1",
                           "org.bluez.GattCharacteristic1", "org.bluez.GattCharacteristic1", "org.bluez.GattCharacteristic1",
                           "org.bluez.GattCharacteristic1"}; /* 每个对象的接口。 */
    const char *uuids[] = {GLASS_AUDIO, GLASS_CODEC, GLASS_CONTROL, GLASS_SYNC}; /* 使用实际协议 UUID。 */
    const char *text; /* 当前要附加的字符串。 */
    dbus_bool_t yes = TRUE, is_connected = connected; /* 布尔值必须使用 D-Bus 类型。 */
    int i; /* 对象下标。 */

    assert(NULL != reply); /* 测试本身不能忽略分配失败。 */
    if (!strcmp(mode, "malformed")) { /* 验证客户端拒绝错误的 ObjectManager 类型。 */
        text = "not-an-object-dictionary"; /* 故意提供不兼容布局。 */
        assert(dbus_message_append_args(reply, DBUS_TYPE_STRING, &text, DBUS_TYPE_INVALID)); /* 发送错误签名。 */
        return reply; /* 客户端应显式失败而不是崩溃。 */
    }
    dbus_message_iter_init_append(reply, &root); /* 从第一个回复参数开始。 */
    assert(dbus_message_iter_open_container(&root, DBUS_TYPE_ARRAY, "{oa{sa{sv}}}", &objects)); /* 外层对象字典。 */
    for (i = 0; i < (strncmp(mode, "omi_", 4) ? 6 : 7); i++) { /* 保留旧固件对象集，仅 OMI 测试加密特征。 */
        assert(dbus_message_iter_open_container(&objects, DBUS_TYPE_DICT_ENTRY, NULL, &object)); /* 打开对象。 */
        assert(dbus_message_iter_append_basic(&object, DBUS_TYPE_OBJECT_PATH, &paths[i])); /* 指定对象路径。 */
        assert(dbus_message_iter_open_container(&object, DBUS_TYPE_ARRAY, "{sa{sv}}", &interfaces)); /* 接口字典。 */
        assert(dbus_message_iter_open_container(&interfaces, DBUS_TYPE_DICT_ENTRY, NULL, &iface)); /* 打开当前接口。 */
        assert(dbus_message_iter_append_basic(&iface, DBUS_TYPE_STRING, &types[i])); /* 写入接口名。 */
        assert(dbus_message_iter_open_container(&iface, DBUS_TYPE_ARRAY, "{sv}", &props)); /* 打开属性字典。 */
        if (0 == i) { /* 控制器具有真实布尔属性。 */
            add_property(&props, "Powered", DBUS_TYPE_BOOLEAN, "b", &yes); /* 表示模拟控制器已开启。 */
        } else if (1 == i) { /* 设备对象用于扫描和精确地址定位。 */
            text = "02:00:00:00:00:01"; /* 本地管理的合成地址。 */
            add_property(&props, "Address", DBUS_TYPE_STRING, "s", &text); /* 允许地址匹配。 */
            text = "OMI Glass"; /* 模拟当前固件广播名。 */
            add_property(&props, "Name", DBUS_TYPE_STRING, "s", &text); /* 允许扫描展示候选。 */
            text = BASE; /* 设备属于当前虚拟控制器。 */
            add_property(&props, "Adapter", DBUS_TYPE_OBJECT_PATH, "o", &text); /* 多控制器过滤依据。 */
            add_property(&props, "Connected", DBUS_TYPE_BOOLEAN, "b", &is_connected); /* 反映连接调用状态。 */
        } else if (2 == i) { /* 明确服务归属。 */
            text = GLASS_SERVICE; /* 兼容服务 UUID。 */
            add_property(&props, "UUID", DBUS_TYPE_STRING, "s", &text); /* 客户端据此定位服务。 */
            text = DEV; /* 服务仅属于测试设备。 */
            add_property(&props, "Device", DBUS_TYPE_OBJECT_PATH, "o", &text); /* 防止跨设备误匹配。 */
        } else { /* 为每个特征配置 UUID 和服务归属。 */
            text = uuids[i - 3]; /* 按固定顺序选择特征类型。 */
            add_property(&props, "UUID", DBUS_TYPE_STRING, "s", &text); /* 写入该特征 UUID。 */
            text = SVC; /* 特征归属于指定服务。 */
            add_property(&props, "Service", DBUS_TYPE_OBJECT_PATH, "o", &text); /* 客户端必须核对该属性。 */
        }
        assert(dbus_message_iter_close_container(&iface, &props)); /* 完成属性数组。 */
        assert(dbus_message_iter_close_container(&interfaces, &iface)); /* 完成接口项。 */
        assert(dbus_message_iter_close_container(&object, &interfaces)); /* 完成接口数组。 */
        assert(dbus_message_iter_close_container(&objects, &object)); /* 完成对象项。 */
    }
    assert(dbus_message_iter_close_container(&root, &objects)); /* 完成整个对象字典。 */
    return reply; /* 由服务主循环统一发送和释放。 */
}

/* 作用  通过测试套接字发送合成的音频通知。
 * 输入  描述符、发包数及损坏帧标志。
 * 输出  向接收端写入指定场景的数据，无返回值。 */
static void send_audio(int fd, unsigned int count, int corrupt)
{
    OpusEncoder *encoder = NULL; /* 只生成测试静音。 */
    opus_int16 pcm[AUDIO_SAMPLES] = {0}; /* 人工样本不包含生物特征。 */
    uint8_t packet[AUDIO_PACKET_MAX] = {0}; /* 包头和编码负载。 */
    int error, size; /* 编码初始化和实际负载长度。 */
    unsigned int i; /* 要发送的帧下标。 */
    uint16_t sequence; /* 从回绕附近开始，测试客户端处理。 */

    encoder = opus_encoder_create(AUDIO_RATE, 1, OPUS_APPLICATION_VOIP, &error); /* 使用公开编码接口合成负载。 */
    assert(NULL != encoder && OPUS_OK == error); /* 编码器必须有效。 */
    size = opus_encode(encoder, pcm, AUDIO_SAMPLES, packet + 3, AUDIO_PACKET_MAX - 3); /* 生成合法 20ms 包。 */
    assert(0 < size); /* 编码失败不能当接收失败。 */
    if (corrupt) { /* 构造包时长正确但内部 CBR 长度非法的负载。 */
        packet[3] = 0x01; /* 两个 10ms 单声道帧，总时长仍为 20ms。 */
        packet[4] = 0; /* 两帧 CBR 的剩余长度为奇数，解码必须拒绝。 */
        size = 2; /* 保留损坏负载用于验证深层解码错误。 */
    }
    for (i = 0; i < count; i++) { /* 可生成超过客户端单轮 64 包的断线积压。 */
        sequence = (uint16_t)(65530U + i); /* 覆盖 65535 到 0 的回绕。 */
        packet[0] = (uint8_t)sequence; /* 包号低字节。 */
        packet[1] = (uint8_t)(sequence >> 8); /* 包号高字节。 */
        assert(size + 3 == send(fd, packet, (size_t)size + 3, MSG_NOSIGNAL)); /* 每个 seqpacket 对应一条通知。 */
    }
    opus_encoder_destroy(encoder); /* 释放合成编码器。 */
}

/* 作用  在隔离总线上模拟眼镜及 BlueZ 服务。
 * 输入  命令行提供的就绪文件路径和模拟模式。
 * 输出  发布就绪标记并在消息循环中回应，测试结束由外部停止。 */
int main(int argc, char **argv)
{
    DBusError error; /* 隔离会话总线的错误对象。 */
    DBusConnection *bus = NULL; /* 测试服务不访问系统蓝牙总线。 */
    DBusMessage *request = NULL, *reply = NULL; /* 每轮请求和回复。 */
    DBusMessageIter root, value, bytes, options, entry, variant; /* 解析和构造方法参数。 */
    const char *mode, *interface, *name, *key, *type; /* 受控测试模式和方法字段。 */
    dbus_bool_t boolean = TRUE; /* Powered/ServicesResolved 的模拟值。 */
    dbus_uint16_t mtu; /* 通过真正 FD 传递返回的 MTU。 */
    unsigned char codec, *command = NULL, sync_reply[5] = {0}; /* 编码类型、写入字节和加密回复。 */
    int connected = 0, sockets[2] = {-1, -1}, notify = -1, count, file; /* 服务状态和资源句柄。 */
    int omi, paired, secured = 0, enabled, pending = 0; /* OMI 配对、握手和采集许可的测试状态。 */

    assert(3 == argc); /* shell 提供 ready 文件与测试模式。 */
    mode = argv[2]; /* 不使用未验证的外部服务配置。 */
    omi = !strncmp(mode, "omi_", 4); /* 其他模式继续模拟旧版。 */
    paired = strcmp(mode, "omi_on") && strcmp(mode, "omi_unpaired"); /* 开启用例模拟首次配对，未配对用例禁止自动配对。 */
    enabled = !strcmp(mode, "omi_off"); /* 撤回用例从已经允许的状态开始。 */
    dbus_error_init(&error); /* 初始化总线错误结构。 */
    bus = dbus_bus_get_private(DBUS_BUS_SESSION, &error); /* 仅连接 dbus-run-session 创建的临时总线。 */
    assert(NULL != bus); /* 测试总线必须已启动。 */
    assert(DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER == dbus_bus_request_name(bus, "org.bluez", DBUS_NAME_FLAG_DO_NOT_QUEUE, &error)); /* 独占临时服务名。 */
    file = open(argv[1], O_WRONLY | O_CREAT | O_EXCL, 0600); /* 通知 shell 服务名已取得。 */
    assert(0 <= file); /* 不覆盖既有用户文件。 */
    assert(0 == close(file)); /* 就绪文件无需保留打开句柄。 */
    for (;;) { /* 模拟服务只在该测试子进程中运行。 */
        assert(dbus_connection_read_write(bus, 100)); /* 通过真实总线等待方法。 */
        request = dbus_connection_pop_message(bus); /* 取得当前待处理消息。 */
        if (NULL == request) /* 超时或尚无消息。 */
            continue; /* 不处理不存在的请求。 */
        if (DBUS_MESSAGE_TYPE_METHOD_CALL != dbus_message_get_type(request)) { /* 忽略总线自己的名称通知。 */
            dbus_message_unref(request); /* 释放非方法消息。 */
            continue; /* 等待下一调用。 */
        }
        reply = dbus_message_new_method_return(request); /* 默认方法成功空回复。 */
        assert(NULL != reply); /* 检查测试消息分配。 */
        if (dbus_message_is_method_call(request, "org.freedesktop.DBus.ObjectManager", "GetManagedObjects")) { /* 返回标准对象图。 */
            dbus_message_unref(reply); /* 使用专门构造的字典回复。 */
            reply = managed(request, mode, connected); /* 每次反映当前连接状态。 */
        } else if (dbus_message_is_method_call(request, "org.freedesktop.DBus.Properties", "Get")) { /* 返回客户端必需的布尔属性。 */
            assert(dbus_message_get_args(request, &error, DBUS_TYPE_STRING, &interface, DBUS_TYPE_STRING, &name, DBUS_TYPE_INVALID)); /* 核对 ss 参数。 */
            boolean = !strcmp(name, "Connected") ? connected : TRUE; /* 按方法报告当前连接状态。 */
            if (!strcmp(name, "Paired")) /* 新固件需要实际配对状态。 */
                boolean = paired; /* 只有主动配对的用例才能改变该值。 */
            dbus_message_iter_init_append(reply, &root); /* Get 返回单个 variant。 */
            assert(dbus_message_iter_open_container(&root, DBUS_TYPE_VARIANT, "b", &value)); /* 属性类型为布尔。 */
            assert(dbus_message_iter_append_basic(&value, DBUS_TYPE_BOOLEAN, &boolean)); /* 写入属性值。 */
            assert(dbus_message_iter_close_container(&root, &value)); /* 完成 variant。 */
        } else if (dbus_message_is_method_call(request, "org.bluez.Device1", "Connect")) { /* 客户端显式建立连接。 */
            connected = 1; /* 后续属性读取返回已解析状态。 */
        } else if (dbus_message_is_method_call(request, "org.bluez.Device1", "Pair")) { /* 只有明确指定的模式允许首次配对。 */
            assert(!strcmp(mode, "omi_on") && connected && !paired); /* 不允许默认配对或重复配对。 */
            paired = 1; /* 后续安全握手可以使用此配对。 */
        } else if (dbus_message_is_method_call(request, "org.bluez.Device1", "Disconnect")) { /* 客户端清理自己的连接。 */
            connected = 0; /* 结束模拟连接。 */
        } else if (dbus_message_is_method_call(request, "org.bluez.GattCharacteristic1", "ReadValue")) { /* 编码特征读取。 */
            if (dbus_message_has_path(request, SYNC)) { /* 从加密特征读取当前授权应答。 */
                assert(omi && paired && secured && 0 != sync_reply[1]); /* 不允许跳过握手或查询写入。 */
                sync_reply[0] = pending ? 1 : 0; /* 许可变更先模拟一次 pending。 */
                command = sync_reply; /* 将当前状态及请求号返回给客户端。 */
                count = pending ? 3 : 5; /* pending 不携带业务字段。 */
                pending = 0; /* 下一次读取返回实际状态。 */
            } else { /* 原有编码特征只报告单字节 codec。 */
                assert(dbus_message_has_path(request, CODEC)); /* 避免意外读取的特征被吞掉。 */
                codec = !strcmp(mode, "bad_codec") ? 20 : 21; /* 故障模式不能被客户端绕过。 */
                command = &codec; /* fixed_array 需要传字节指针地址。 */
                count = 1; /* 编码返回一个字节。 */
            }
            dbus_message_iter_init_append(reply, &root); /* ay 为唯一返回参数。 */
            assert(dbus_message_iter_open_container(&root, DBUS_TYPE_ARRAY, "y", &bytes)); /* 创建数组。 */
            assert(dbus_message_iter_append_fixed_array(&bytes, DBUS_TYPE_BYTE, &command, count)); /* 返回编码或采集许可载荷。 */
            assert(dbus_message_iter_close_container(&root, &bytes)); /* 完成应答数组。 */
        } else if (dbus_message_is_method_call(request, "org.bluez.GattCharacteristic1", "AcquireNotify")) { /* 使用真正 Unix FD 测试接收路线。 */
            assert(!omi || (paired && secured && 1 == sync_reply[1] && strcmp(mode, "omi_off"))); /* OMI 必须先握手并查询，撤回操作不订阅。 */
            if (!strcmp(mode, "no_acquire")) { /* 当前服务故意不提供 AcquireNotify。 */
                dbus_message_unref(reply); /* 改成标准错误回复。 */
                reply = dbus_message_new_error(request, "org.bluez.Error.NotSupported", "test unsupported"); /* 客户端必须明确失败。 */
            } else { /* 正常和小 MTU 模式均返回真实 socket。 */
                assert(0 == socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sockets)); /* 保持通知边界。 */
                mtu = !strcmp(mode, "low_mtu") ? 23 : 247; /* 测试真实值判断，而非固定 517。 */
                assert(dbus_message_append_args(reply, DBUS_TYPE_UNIX_FD, &sockets[0], DBUS_TYPE_UINT16, &mtu, DBUS_TYPE_INVALID)); /* 消息持有 FD 的副本。 */
                assert(0 == close(sockets[0])); /* 测试服务释放传输端原始引用。 */
                notify = sockets[1]; /* 服务仅保留发包端。 */
            }
        } else if (dbus_message_is_method_call(request, "org.bluez.GattCharacteristic1", "WriteValue")) { /* 验证真实控制请求参数。 */
            if (!strcmp(mode, "control_error")) { /* 模拟请求已发出但设备拒绝控制。 */
                dbus_message_unref(reply); /* 用真实错误回复替换空成功回复。 */
                reply = dbus_message_new_error(request, "org.bluez.Error.Failed", "test command rejected"); /* 客户端必须显示并保留失败。 */
                goto send_reply; /* 不生成音频，不偷偷把失败变成成功。 */
            }
            assert(dbus_message_has_signature(request, "aya{sv}")); /* 必须使用字节数组加选项字典。 */
            assert(dbus_message_iter_init(request, &root)); /* 进入命令数组。 */
            dbus_message_iter_recurse(&root, &bytes); /* 取得实际命令字节。 */
            dbus_message_iter_get_fixed_array(&bytes, &command, &count); /* 检查字节数量。 */
            dbus_message_iter_next(&root); /* 进入写入选项字典。 */
            dbus_message_iter_recurse(&root, &options); /* 读取唯一 type 字典项。 */
            dbus_message_iter_recurse(&options, &entry); /* 进入属性名和值。 */
            dbus_message_iter_get_basic(&entry, &key); /* 读取选项键。 */
            assert(!strcmp(key, "type")); /* 写入模式不可缺失。 */
            dbus_message_iter_next(&entry); /* 移到 variant。 */
            dbus_message_iter_recurse(&entry, &variant); /* 取得字符串值。 */
            dbus_message_iter_get_basic(&variant, &type); /* 读取请求类型。 */
            assert(!strcmp(type, "request")); /* 不能误用无响应命令。 */
            if (dbus_message_has_path(request, SYNC)) { /* 验证加密查询或明确的许可设置。 */
                assert(omi && secured && 3 <= count && 0 == command[2]); /* 只有加密连接可用，请求头必须完整。 */
                if (3 == count && 0x0c == command[0]) { /* 初次读取当前采集授权。 */
                    assert(1 == command[1]); /* 初始化从请求号一开始。 */
                } else { /* 开启和撤回是两条另外的明确请求。 */
                    assert(4 == count && 0x0b == command[0] && 2 == command[1]); /* 校验请求类型、长度和序号。 */
                    assert((1 == command[3] && 0 <= notify && !strcmp(mode, "omi_on")) ||
                           (0 == command[3] && 0 > notify && !strcmp(mode, "omi_off"))); /* 开启要等待音频就绪，撤回不依赖订阅。 */
                    enabled = command[3]; /* 模拟眼镜采用明确的许可。 */
                    pending = 1; /* 第一条设置应答以 pending 开始。 */
                }
                sync_reply[1] = command[1]; /* 回显当前请求号低字节。 */
                sync_reply[3] = (unsigned char)enabled; /* 反映设置后的采集授权。 */
                sync_reply[4] = enabled ? 0 : 3; /* 撤回时固件回执应确认关闭阶段。 */
                goto send_reply; /* 同步指令不触发实时音频。 */
            }
            assert(dbus_message_has_path(request, CONTROL) && 1 == count); /* 启动和握手都是单字节控制。 */
            if (0x36 == command[0]) { /* 当前 OMI 固件有明确的安全握手步骤。 */
                assert(omi && paired && !secured); /* 未配对或已经握手时不接受此操作。 */
                secured = 1; /* 确认当前连接的后续加密调用。 */
                goto send_reply; /* 加密握手不开始录音。 */
            }
            if (0x31 == command[0] && !strcmp(mode, "screen_live")) /* 仅联合测试模拟眼镜接受明确的停止请求。 */
                goto send_reply; /* 停止时不伪造额外的音频通知。 */
            assert(0x30 == command[0] && (!omi || enabled)); /* 只有已经授权的 OMI 才接受开始录音。 */
            assert(0 <= notify); /* 发包必须在取得通知后发生。 */
            send_audio(notify, !strcmp(mode, "drop") ? 130 : 3, !strcmp(mode, "bad_opus")); /* 同时覆盖深层解码错误和断线积压。 */
            if (!strcmp(mode, "drop")) { /* 模拟发完数据立即断线。 */
                close(notify); /* 让客户端同时看到可读与 HUP。 */
                notify = -1; /* 避免清理时重复关闭。 */
            }
        } else { /* 发现方法只需确认客户端传入了标准接口。 */
            assert(dbus_message_is_method_call(request, "org.bluez.Adapter1", "SetDiscoveryFilter") ||
                   dbus_message_is_method_call(request, "org.bluez.Adapter1", "StartDiscovery") ||
                   dbus_message_is_method_call(request, "org.bluez.Adapter1", "StopDiscovery")); /* 未预期方法应使测试失败。 */
        }
send_reply:
        assert(dbus_connection_send(bus, reply, NULL)); /* 将回复发送给真实客户端。 */
        dbus_connection_flush(bus); /* 测试服务保证方法回复及时到达。 */
        dbus_message_unref(reply); /* 回收当前回复。 */
        dbus_message_unref(request); /* 回收当前请求。 */
    }
}
