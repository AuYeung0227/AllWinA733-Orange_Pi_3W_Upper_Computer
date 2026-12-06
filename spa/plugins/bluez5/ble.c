#include <ctype.h> /* 将地址统一为 BlueZ 对象路径中的大写形式。 */
#include <errno.h> /* socket/close 的系统错误。 */
#include <fcntl.h> /* 设置通知 FD 的关闭继承标志。 */
#include <stdio.h> /* 显示诊断和扫描结果。 */
#include <string.h> /* 比较 UUID、接口与属性名。 */
#include <sys/socket.h> /* 校验通知 socket 的数据包边界类型。 */
#include <time.h> /* 为有界的采集授权查询设置轮询间隔。 */
#include <unistd.h> /* 关闭 AcquireNotify 返回的句柄。 */
#include "ble.h" /* 当前模块的私有连接状态与公开接口。 */
#include "protocol.h" /* 眼镜 UUID 和最小实际 MTU。 */
#include "recording.h" /* 用单调时钟限制初始化等待时间。 */

#define BLUEZ "org.bluez" /* 系统蓝牙服务的标准总线名。 */
#define ADAPTER "org.bluez.Adapter1" /* 发现和控制器状态接口。 */
#define DEVICE "org.bluez.Device1" /* 设备连接和服务解析接口。 */
#define SERVICE "org.bluez.GattService1" /* 已发现 GATT 服务接口。 */
#define CHARACTERISTIC "org.bluez.GattCharacteristic1" /* GATT 特征读写接口。 */
#define PROPERTIES "org.freedesktop.DBus.Properties" /* 标准属性读取接口。 */

/* 作用  提交一次阻塞式 BlueZ 方法调用并处理总线错误。
 * 输入  连接 link 和待发送消息 message，本函数接管该消息。
 * 输出  返回由调用者释放的回复消息，失败返回 NULL。 */
static DBusMessage *call(struct ble_link *link, DBusMessage *message)
{
    DBusError error; /* 总线错误不能通过 errno 解释。 */
    DBusMessage *reply = NULL; /* 成功后由调用点释放返回消息。 */

    if (NULL == message) { /* 消息分配或组装失败不能继续发送。 */
        fprintf(stderr, "D-Bus 消息内存不足\n"); /* 给出明确的初始化失败原因。 */
        return NULL; /* 不伪造空回复。 */
    }
    dbus_error_init(&error); /* 按库要求初始化错误对象。 */
    reply = dbus_connection_send_with_reply_and_block(link->bus, message, 10000, &error); /* 初始化/低频控制等待上限为十秒。 */
    dbus_message_unref(message); /* 请求消息的所有权在此统一释放。 */
    if (dbus_error_is_set(&error)) { /* 错误名和正文来自 D-Bus API。 */
        fprintf(stderr, "BlueZ: %s: %s\n", error.name, error.message); /* 报告真实错误，不静默切换控制通道。 */
        dbus_error_free(&error); /* 释放错误正文。 */
    }
    return reply; /* NULL 表示请求没有成功回复。 */
}

/* 作用  调用没有参数的 BlueZ 方法。
 * 输入  连接、对象路径、接口名和方法名。
 * 输出  返回待释放的回复消息，失败返回 NULL。 */
static DBusMessage *simple_call(struct ble_link *link, const char *path, const char *interface, const char *method)
{
    return call(link, dbus_message_new_method_call(BLUEZ, path, interface, method)); /* 只用于当前 BlueZ 模块的无参数方法。 */
}

/* 作用  执行只需确认成功与否的无参方法。
 * 输入  连接、对象路径、接口及方法。
 * 输出  处理并释放回复，成功返回 0，失败返回 -1。 */
static int empty_method(struct ble_link *link, const char *path, const char *interface, const char *method)
{
    DBusMessage *reply = simple_call(link, path, interface, method); /* 获取标准空参数调用结果。 */

    if (NULL == reply) /* 超时、权限或设备失败均不能当成成功。 */
        return -1; /* 上层决定清理。 */
    dbus_message_unref(reply); /* 释放成功回复。 */
    return 0; /* 方法已回复，业务完成仍以实际状态为准。 */
}

/* 作用  经 D-Bus 读取设备或控制器的布尔属性。
 * 输入  连接、对象路径、接口名及属性名。
 * 输出  返回 1 或 0 表示属性值，读取失败返回 -1。 */
static int get_boolean(struct ble_link *link, const char *path, const char *interface, const char *name)
{
    DBusMessage *message = NULL, *reply = NULL; /* 当前调用独占的请求和回复。 */
    DBusMessageIter iter, value; /* 属性通过 variant 返回。 */
    dbus_bool_t enabled = FALSE; /* 缺少有效布尔值时默认不满足条件。 */
    int result = -1; /* 失败与 false 必须区分。 */

    message = dbus_message_new_method_call(BLUEZ, path, PROPERTIES, "Get"); /* 准备读取指定接口的属性。 */
    if (NULL == message) /* 不能向 NULL 消息追加参数。 */
        return -1; /* 报告资源失败。 */
    if (!dbus_message_append_args(message, DBUS_TYPE_STRING, &interface, DBUS_TYPE_STRING, &name, DBUS_TYPE_INVALID)) { /* 按 ss 签名写入接口和属性名。 */
        dbus_message_unref(message); /* 失败时释放尚未发送的消息。 */
        return -1; /* 不发送半截参数。 */
    }
    reply = call(link, message); /* call 接管请求的释放。 */
    if (NULL == reply) /* 服务不可达或属性读取失败。 */
        return -1; /* 不把失败解释为 false。 */
    if (dbus_message_has_signature(reply, "v") && dbus_message_iter_init(reply, &iter)) { /* 回复必须是一个 variant。 */
        dbus_message_iter_recurse(&iter, &value); /* 进入实际属性值。 */
        if (DBUS_TYPE_BOOLEAN == dbus_message_iter_get_arg_type(&value)) { /* 检查类型后才能写入布尔变量。 */
            dbus_message_iter_get_basic(&value, &enabled); /* 取得属性快照。 */
            result = enabled ? 1 : 0; /* true 与 false 分别映射为 1 和 0。 */
        }
    }
    dbus_message_unref(reply); /* 迭代器引用结束后释放消息。 */
    return result; /* 读取失败返回 -1。 */
}

/* 作用  在 BlueZ 接口字典中找到指定属性。
 * 输入  接口迭代器、接口名、属性名及接收位置 result。
 * 输出  找到返回 1 并填写迭代器，否则返回 0。 */
static int property(DBusMessageIter interfaces, const char *interface, const char *name, DBusMessageIter *result)
{
    DBusMessageIter items, entry, props, item, variant; /* 逐层读取 a{sa{sv}}，不访问迭代器内部字段。 */
    const char *key = NULL; /* 字符串只在原消息持有期间有效。 */

    if (DBUS_TYPE_ARRAY != dbus_message_iter_get_arg_type(&interfaces)) /* 对象接口列表必须为数组。 */
        return 0; /* 不在错误类型上递归。 */
    dbus_message_iter_recurse(&interfaces, &items); /* 进入接口字典。 */
    while (DBUS_TYPE_DICT_ENTRY == dbus_message_iter_get_arg_type(&items)) { /* 逐个接口查找。 */
        dbus_message_iter_recurse(&items, &entry); /* 取得接口名与属性字典。 */
        dbus_message_iter_get_basic(&entry, &key); /* GetManagedObjects 签名已由调用点核验。 */
        dbus_message_iter_next(&entry); /* 移到该接口的属性数组。 */
        if (!strcmp(key, interface)) { /* 只读取指定接口。 */
            dbus_message_iter_recurse(&entry, &props); /* 进入属性字典。 */
            while (DBUS_TYPE_DICT_ENTRY == dbus_message_iter_get_arg_type(&props)) { /* 查找所需属性。 */
                dbus_message_iter_recurse(&props, &item); /* 取得属性名和 variant。 */
                dbus_message_iter_get_basic(&item, &key); /* 读取当前属性名。 */
                dbus_message_iter_next(&item); /* 移动到 variant。 */
                if (!strcmp(key, name)) { /* 只返回精确匹配的属性。 */
                    dbus_message_iter_recurse(&item, &variant); /* 取得 variant 中的真实类型。 */
                    *result = variant; /* 复制公开迭代器值，消息仍由调用方持有。 */
                    return 1; /* 表示找到了属性。 */
                }
                dbus_message_iter_next(&props); /* 处理下一属性。 */
            }
        }
        dbus_message_iter_next(&items); /* 处理下一接口。 */
    }
    return 0; /* 对象未提供所需属性。 */
}

/* 作用  从接口属性中借用字符串值。
 * 输入  接口迭代器、接口名和属性名。
 * 输出  返回由原消息持有的字符串，不存在或类型不符返回 NULL。 */
static const char *string_property(DBusMessageIter interfaces, const char *interface, const char *name)
{
    DBusMessageIter value; /* 指向属性的实际值。 */
    const char *text = NULL; /* 缺少或类型不符时返回 NULL。 */
    int type; /* 字符串和对象路径均可按 const char * 读取。 */

    if (!property(interfaces, interface, name, &value)) /* 先确认属性确实存在。 */
        return NULL; /* 不将缺失值当成空字符串。 */
    type = dbus_message_iter_get_arg_type(&value); /* 读取类型标识。 */
    if (DBUS_TYPE_STRING != type && DBUS_TYPE_OBJECT_PATH != type) /* 只接受这两种文本类型。 */
        return NULL; /* 避免错误的 get_basic 写入。 */
    dbus_message_iter_get_basic(&value, &text); /* 返回原消息中的只读文本。 */
    return text; /* 调用点须在释放原消息前使用。 */
}

/* 作用  取得 BlueZ 当前管理的对象集合。
 * 输入  连接 link 及接收对象迭代器的 items。
 * 输出  返回持有迭代器数据的消息，调用者用完释放，失败返回 NULL。 */
static DBusMessage *objects(struct ble_link *link, DBusMessageIter *items)
{
    DBusMessage *reply = simple_call(link, "/", "org.freedesktop.DBus.ObjectManager", "GetManagedObjects"); /* 获取服务与设备快照。 */
    DBusMessageIter root; /* 回复最外层的数组。 */

    if (NULL == reply) /* 总线调用失败。 */
        return NULL; /* 调用方不得继续遍历。 */
    if (!dbus_message_has_signature(reply, "a{oa{sa{sv}}}") || !dbus_message_iter_init(reply, &root)) { /* 整体签名先于内部解析验证。 */
        fprintf(stderr, "GetManagedObjects 回复签名不兼容\n"); /* 不猜测未知布局。 */
        dbus_message_unref(reply); /* 释放错误回复。 */
        return NULL; /* 将不兼容作为明确错误。 */
    }
    dbus_message_iter_recurse(&root, items); /* 进入对象字典。 */
    return reply; /* 调用方遍历完毕后释放。 */
}

/* 作用  拆出对象路径和对应的接口字典。
 * 输入  表示单个对象的 item、接收接口迭代器的地址。
 * 输出  返回消息内的路径并填写 interfaces。 */
static const char *object_fields(DBusMessageIter item, DBusMessageIter *interfaces)
{
    DBusMessageIter fields; /* 当前字典项中的对象路径和接口数组。 */
    const char *path = NULL; /* 路径文本归原消息所有。 */

    dbus_message_iter_recurse(&item, &fields); /* 签名已经保证这是对象字典项。 */
    dbus_message_iter_get_basic(&fields, &path); /* 读取对象路径。 */
    dbus_message_iter_next(&fields); /* 移到接口字典数组。 */
    *interfaces = fields; /* 将只读视图交给本轮属性解析。 */
    return path; /* 消息释放前路径有效。 */
}

/* 作用  确认目标设备对象已进入 BlueZ 缓存。
 * 输入  含目标设备路径的连接上下文 link。
 * 输出  发现返回 1，尚未发现返回 0，查询失败返回 -1。 */
static int device_known(struct ble_link *link)
{
    DBusMessageIter items, interfaces; /* 对象和接口遍历位置。 */
    DBusMessage *reply = objects(link, &items); /* 获取当前缓存中的目标设备。 */
    const char *path; /* 当前对象路径。 */
    int found = 0; /* 不把总线失败解释为已经发现。 */

    if (NULL == reply) /* 无法获取设备列表。 */
        return -1; /* 由连接初始化终止。 */
    while (DBUS_TYPE_DICT_ENTRY == dbus_message_iter_get_arg_type(&items)) { /* 遍历对象。 */
        path = object_fields(items, &interfaces); /* 获取本轮的路径和接口。 */
        if (!strcmp(path, link->device) && NULL != string_property(interfaces, DEVICE, "Address")) /* 精确匹配指定控制器上的设备对象。 */
            found = 1; /* 不因同名设备误连接。 */
        dbus_message_iter_next(&items); /* 移动到下一对象。 */
    }
    dbus_message_unref(reply); /* 所有借用文本读取结束。 */
    return found; /* 返回目标是否存在。 */
}

/* 作用  在选定适配器上启动 LE 发现。
 * 输入  已打开的 BlueZ 连接 link。
 * 输出  成功返回 0 并记录发现状态，失败返回 -1。 */
static int start_discovery(struct ble_link *link)
{
    DBusMessage *message = NULL, *reply = NULL; /* 发现过滤器的请求与回复。 */
    DBusMessageIter root, dict, entry, variant; /* 构造 Transport=le 的 a{sv}。 */
    const char *key = "Transport", *value = "le"; /* 只发现 BLE，不启动经典蓝牙查询。 */
    int ok; /* 累计消息构造结果。 */

    message = dbus_message_new_method_call(BLUEZ, link->adapter, ADAPTER, "SetDiscoveryFilter"); /* 为本客户端设置发现条件。 */
    if (NULL == message) /* 检查消息分配。 */
        return -1; /* 不继续追加参数。 */
    dbus_message_iter_init_append(message, &root); /* 初始化参数写入位置。 */
    ok = dbus_message_iter_open_container(&root, DBUS_TYPE_ARRAY, "{sv}", &dict); /* 创建过滤器字典。 */
    ok = ok && dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry); /* 创建 Transport 项。 */
    ok = ok && dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key); /* 写入属性名。 */
    ok = ok && dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "s", &variant); /* 写入字符串 variant。 */
    ok = ok && dbus_message_iter_append_basic(&variant, DBUS_TYPE_STRING, &value); /* 选择 LE 传输。 */
    ok = ok && dbus_message_iter_close_container(&entry, &variant); /* 结束属性值。 */
    ok = ok && dbus_message_iter_close_container(&dict, &entry); /* 结束字典项。 */
    ok = ok && dbus_message_iter_close_container(&root, &dict); /* 结束过滤器字典。 */
    if (!ok) { /* 内存不足不能发送半构造消息。 */
        dbus_message_unref(message); /* 释放请求及已附加参数。 */
        return -1; /* 报告初始化失败。 */
    }
    reply = call(link, message); /* 让 BlueZ 应用过滤器。 */
    if (NULL == reply) /* 过滤器不受支持或权限失败。 */
        return -1; /* 不静默改变发现类型。 */
    dbus_message_unref(reply); /* 回收过滤器回复。 */
    if (0 > empty_method(link, link->adapter, ADAPTER, "StartDiscovery")) /* 获取本进程的发现会话。 */
        return -1; /* 没有会话就不执行 StopDiscovery。 */
    link->discovering = 1; /* 只记录自己已取得的发现资源。 */
    return 0; /* 扫描已经启动。 */
}

/* 作用  停止本连接发起的发现会话。
 * 输入  连接上下文 link。
 * 输出  清理发现状态，无返回值。 */
static void stop_discovery(struct ble_link *link)
{
    if (link->discovering) { /* 仅释放自己的发现会话。 */
        empty_method(link, link->adapter, ADAPTER, "StopDiscovery"); /* 失败会显示真实总线错误。 */
        link->discovering = 0; /* 总线关闭也会回收会话，不重复释放。 */
    }
}

/* 作用  按广播服务或设备名筛选眼镜候选。
 * 输入  一个设备的 BlueZ 接口及属性。
 * 输出  候选返回 1，否则返回 0。 */
static int compatible(DBusMessageIter interfaces)
{
    DBusMessageIter value, items; /* 设备广告中的 UUID 数组。 */
    const char *uuid, *name; /* 只读取原回复中的文本。 */

    name = string_property(interfaces, DEVICE, "Name"); /* 名称用于兼容当前固件广播。 */
    if (NULL != name && !strcmp(name, "OMI Glass")) /* 仅用于扫描展示，不作为最终连接身份。 */
        return 1; /* 后续连接仍严格检查服务与 codec。 */
    if (!property(interfaces, DEVICE, "UUIDs", &value) || DBUS_TYPE_ARRAY != dbus_message_iter_get_arg_type(&value)) /* 没有 UUID 列表时不能按服务匹配。 */
        return 0; /* 不显示无关设备。 */
    dbus_message_iter_recurse(&value, &items); /* 进入 UUID 字符串数组。 */
    while (DBUS_TYPE_STRING == dbus_message_iter_get_arg_type(&items)) { /* 逐一比较服务。 */
        dbus_message_iter_get_basic(&items, &uuid); /* 读取当前 UUID。 */
        if (!strcmp(uuid, GLASS_SERVICE)) /* 必须是已知眼镜服务。 */
            return 1; /* 允许显示该扫描候选。 */
        dbus_message_iter_next(&items); /* 查看下一 UUID。 */
    }
    return 0; /* 没有兼容的广告信息。 */
}

/* 作用  打开系统总线并核对目标蓝牙控制器。
 * 输入  待初始化的 link 及适配器名 adapter。
 * 输出  成功填入 link 并返回 0，失败返回 -1。 */
int ble_open(struct ble_link *link, const char *adapter)
{
    DBusError error; /* 系统总线连接错误。 */
    int length; /* 对象路径格式化结果。 */
    size_t i; /* 检查 hci 后面的数字。 */

    memset(link, 0, sizeof(*link)); /* 只在创建连接前初始化一次状态。 */
    link->notify_fd = -1; /* FD 0 也可能有效，未取得时必须为 -1。 */
    if (strncmp(adapter, "hci", 3) || '\0' == adapter[3]) /* 限制控制器参数为 hci 加数字。 */
        return -1; /* 不将任意字符串构造成对象路径。 */
    for (i = 3; '\0' != adapter[i]; i++) /* 核验剩余字符。 */
        if (!isdigit((unsigned char)adapter[i])) /* 不接受斜杠等路径字符。 */
            return -1; /* 参数错误需要在连接前处理。 */
    length = snprintf(link->adapter, sizeof(link->adapter), "/org/bluez/%s", adapter); /* 根据用户选择定位 HCI。 */
    if (0 > length || sizeof(link->adapter) <= (size_t)length) /* 检查路径容量。 */
        return -1; /* 不使用截断路径。 */
    dbus_error_init(&error); /* 初始化错误结构。 */
    link->bus = dbus_bus_get_private(DBUS_BUS_SYSTEM, &error); /* 本线程独占系统总线连接。 */
    if (NULL == link->bus) { /* 系统服务或权限不可用。 */
        fprintf(stderr, "D-Bus: %s\n", dbus_error_is_set(&error) ? error.message : "connection failed"); /* 使用库错误内容。 */
        dbus_error_free(&error); /* 错误未设置时 free 也安全。 */
        return -1; /* 不假装蓝牙已就绪。 */
    }
    dbus_connection_set_exit_on_disconnect(link->bus, FALSE); /* 总线断开由程序清理，不直接终止进程。 */
    if (1 != get_boolean(link, link->adapter, ADAPTER, "Powered")) { /* 必须读取到真实的开启状态。 */
        fprintf(stderr, "控制器不可用或未开启；请检查 bluetoothctl show / power on\n"); /* 不自动改变配对或系统安全设置。 */
        return -1; /* 调用者统一关闭已打开总线。 */
    }
    return 0; /* 仅表示控制器和总线初始化成功。 */
}

/* 作用  限时发现并列出兼容的眼镜。
 * 输入  连接、最长扫描秒数、停止标志。
 * 输出  打印候选设备，成功返回 0，总线或发现操作失败返回 -1。 */
int ble_scan(struct ble_link *link, unsigned int seconds, const volatile sig_atomic_t *stop)
{
    DBusMessageIter items, interfaces; /* 扫描结束后遍历对象快照。 */
    DBusMessage *reply = NULL; /* 持有广告和名称文本。 */
    const char *address, *name, *adapter; /* 本轮设备属性。 */
    int64_t deadline = recording_clock_ms(0) + (int64_t)seconds * 1000; /* 采用单调时间限时。 */
    unsigned int count = 0; /* 实际展示的兼容候选数。 */

    if (0 > start_discovery(link)) /* 发起本客户端的 LE 发现。 */
        return -1; /* 不在失败后展示成成功扫描。 */
    printf("扫描 BLE 眼镜，最长 %u 秒……\n", seconds); /* 通过 SSH 提示当前阶段。 */
    while (!*stop && recording_clock_ms(0) < deadline) /* 信号可以提前结束扫描。 */
        if (!dbus_connection_read_write_dispatch(link->bus, 200)) /* 使用总线 I/O 等待，不空转。 */
            break; /* 总线失效时离开等待。 */
    stop_discovery(link); /* 展示结果前释放自己的发现会话。 */
    reply = objects(link, &items); /* 获取扫描和缓存形成的最终快照。 */
    if (NULL == reply) /* 获取失败不能继续遍历。 */
        return -1; /* 向命令行报告失败。 */
    while (DBUS_TYPE_DICT_ENTRY == dbus_message_iter_get_arg_type(&items)) { /* 每个设备最多展示一次。 */
        object_fields(items, &interfaces); /* 读取该对象的接口列表。 */
        adapter = string_property(interfaces, DEVICE, "Adapter"); /* 多控制器时限定来源。 */
        address = string_property(interfaces, DEVICE, "Address"); /* 用户据此明确选择目标。 */
        name = string_property(interfaces, DEVICE, "Name"); /* 设备名称可能不存在。 */
        if (NULL != adapter && !strcmp(adapter, link->adapter) && NULL != address && compatible(interfaces)) { /* 只显示当前控制器的兼容候选。 */
            printf("%s  %s\n", address, NULL == name ? "(unnamed)" : name); /* 地址只在本地终端显示，不自动上传。 */
            count++; /* 累计已展示设备。 */
        }
        dbus_message_iter_next(&items); /* 处理下一对象。 */
    }
    dbus_message_unref(reply); /* 扫描属性不再使用后释放。 */
    printf("兼容候选：%u；包含 BlueZ 缓存，连接时还会重新核验。\n", count); /* 不把缓存结果当成在线证明。 */
    return 0; /* 扫描流程完成，不代表已经连接。 */
}

/* 作用  解析眼镜服务并核对 GATT 特征归属。
 * 输入  已连接设备的 link。
 * 输出  填入音频、编码和控制等特征路径，成功返回 0，特征缺失或歧义返回 -1。 */
static int find_characteristics(struct ble_link *link)
{
    DBusMessageIter items, interfaces, saved; /* 两次遍历同一对象快照。 */
    DBusMessage *reply = objects(link, &items); /* 服务必须来自已经解析的目标设备。 */
    const char *path, *uuid, *parent; /* 当前服务/特征属性。 */
    char service[512] = {0}; /* 记录精确的目标服务路径。 */
    unsigned int services = 0, audio = 0, codec = 0, control = 0, sync = 0; /* 每个已支持特征至多出现一次。 */

    if (NULL == reply) /* 总线调用失败。 */
        return -1; /* 不继续连接初始化。 */
    saved = items; /* 保存首项位置，供第二次遍历。 */
    while (DBUS_TYPE_DICT_ENTRY == dbus_message_iter_get_arg_type(&items)) { /* 第一次定位目标服务。 */
        path = object_fields(items, &interfaces); /* 当前对象路径与接口。 */
        uuid = string_property(interfaces, SERVICE, "UUID"); /* 只有服务对象才提供对应属性。 */
        parent = string_property(interfaces, SERVICE, "Device"); /* 服务必须属于指定设备。 */
        if (NULL != uuid && NULL != parent && !strcmp(uuid, GLASS_SERVICE) && !strcmp(parent, link->device)) { /* 精确匹配服务身份。 */
            if (sizeof(service) <= strlen(path)) /* 避免路径被截断。 */
                goto fail; /* 不兼容对象需要明确失败。 */
            strcpy(service, path); /* 长度核验后保存消息外需要使用的路径。 */
            services++; /* 多个同名服务不能任意选择。 */
        }
        dbus_message_iter_next(&items); /* 查看下一对象。 */
    }
    if (1 != services) /* 必须找到唯一眼镜服务。 */
        goto fail; /* 缺少或重复服务均不能订阅。 */
    items = saved; /* 从首项重新查找该服务的特征。 */
    while (DBUS_TYPE_DICT_ENTRY == dbus_message_iter_get_arg_type(&items)) { /* 第二次匹配录音及加密特征。 */
        path = object_fields(items, &interfaces); /* 取得当前对象字段。 */
        uuid = string_property(interfaces, CHARACTERISTIC, "UUID"); /* 当前特征的协议 UUID。 */
        parent = string_property(interfaces, CHARACTERISTIC, "Service"); /* 明确特征归属。 */
        if (NULL != uuid && NULL != parent && !strcmp(parent, service)) { /* 不接受其他服务中的同名特征。 */
            if (sizeof(link->audio) <= strlen(path)) /* 所有特征路径的容量相同。 */
                goto fail; /* 防止截断对象路径。 */
            if (!strcmp(uuid, GLASS_AUDIO)) { /* 识别音频通知。 */
                strcpy(link->audio, path); /* 保存已校验路径。 */
                audio++; /* 统计唯一性。 */
            } else if (!strcmp(uuid, GLASS_CODEC)) { /* 识别编码读取接口。 */
                strcpy(link->codec, path); /* 保存已校验路径。 */
                codec++; /* 统计唯一性。 */
            } else if (!strcmp(uuid, GLASS_CONTROL)) { /* 识别控制写入接口。 */
                strcpy(link->control, path); /* 保存已校验路径。 */
                control++; /* 统计唯一性。 */
            } else if (!strcmp(uuid, GLASS_SYNC)) { /* 识别当前 OMI 固件的加密特征。 */
                strcpy(link->sync, path); /* 后续在订阅之前查询采集许可。 */
                sync++; /* 拒绝歧义的加密特征。 */
            }
        }
        dbus_message_iter_next(&items); /* 继续查找其他特征。 */
    }
    dbus_message_unref(reply); /* 所需路径均已复制。 */
    return 1 == audio && 1 == codec && 1 == control && 1 >= sync ? 0 : -1; /* 保留旧固件并拒绝重复。 */
fail:
    fprintf(stderr, "眼镜服务/特征缺失、重复或路径过长\n"); /* 不用未知协议继续接收。 */
    dbus_message_unref(reply); /* 失败也释放对象快照。 */
    return -1; /* 将错误交给连接清理。 */
}

/* 作用  调用附带空选项字典的 GATT 方法。
 * 输入  连接、特征路径和方法名。
 * 输出  返回调用者需释放的回复消息，失败返回 NULL。 */
static DBusMessage *dictionary_method(struct ble_link *link, const char *path, const char *method)
{
    DBusMessage *message = dbus_message_new_method_call(BLUEZ, path, CHARACTERISTIC, method); /* 构造只含空选项字典的方法。 */
    DBusMessageIter root, options; /* ReadValue/AcquireNotify 都需要 a{sv}。 */

    if (NULL == message) /* 检查分配。 */
        return NULL; /* 不对空请求继续操作。 */
    dbus_message_iter_init_append(message, &root); /* 从第一个参数开始写入。 */
    if (!dbus_message_iter_open_container(&root, DBUS_TYPE_ARRAY, "{sv}", &options) ||
        !dbus_message_iter_close_container(&root, &options)) { /* 传入合法空字典，不伪造 server-only MTU。 */
        dbus_message_unref(message); /* 回收构造失败的请求。 */
        return NULL; /* 显式报告失败。 */
    }
    return call(link, message); /* call 接管请求，调用点持有回复。 */
}

/* 作用  构造带响应的特征写入消息。
 * 输入  特征路径 path、数据 data 和字节数 count。
 * 输出  返回尚未发送的消息，分配或编码失败返回 NULL。 */
static DBusMessage *write_request(const char *path, const uint8_t *data, int count); /* 同步握手与异步控制共用 ATT 请求构造。 */

/* 作用  以 Write Request 写入一段特征值并等待答复。
 * 输入  连接、特征路径、字节缓冲及其长度。
 * 输出  写入获应答返回 0，构造或发送失败返回 -1。 */
static int write_value(struct ble_link *link, const char *path, const uint8_t *data, int count)
{
    DBusMessage *reply = call(link, write_request(path, data, count)); /* 初始化期间等待眼镜接收写入。 */

    if (NULL == reply) /* 写入被拒或超时。 */
        return -1; /* 结果未知时不重发有副作用的操作。 */
    dbus_message_unref(reply); /* 确认总线应答后回收消息。 */
    return 0; /* 应用状态仍需读回。 */
}

/* 作用  按请求号核验加密管理握手或采集授权回执。
 * 输入  连接、要查询或设置的授权值、请求号及停止标志。
 * 输出  返回固件确认的许可值 0 或 1，失败返回 -1。 */
static int capture_exchange(struct ble_link *link, int capture, uint8_t id, const volatile sig_atomic_t *stop)
{
    uint8_t request[] = {0x0c, id, 0, 0}; /* 请求号是小端两字节，查询时只发送前三个字节。 */
    const struct timespec delay = {.tv_nsec = 50000000L}; /* 等待眼镜状态机推进，间隔 50 毫秒。 */
    int64_t deadline, now; /* 用单调时钟限制等待时间。 */
    DBusMessage *reply; /* 每次读取各自拥有一个回复。 */
    DBusMessageIter root, array; /* 按 BlueZ 的 ay 签名提取消息。 */
    const uint8_t *data; /* 仅在回复消息存活时读取此数组。 */
    int count, status, allowed, phase; /* 解码后独立保存应答的关键字段。 */

    if (0 <= capture) { /* 只有明确要求开关时才发送设置操作。 */
        request[0] = 0x0b; /* 采集许可设置操作。 */
        request[3] = (uint8_t)capture; /* 零撤回，一允许。 */
    }
    if (*stop || 0 > write_value(link, link->sync, request, 0 > capture ? 3 : 4)) /* 用加密特征发出有响应写入。 */
        return -1; /* 失败时不去订阅，也不自动重试。 */
    deadline = recording_clock_ms(0); /* 从写入后开始计算业务应答时限。 */
    if (0 > deadline) /* 系统时钟失败时不进行无限等待。 */
        return -1; /* 不将缺少计时当作成功。 */
    deadline += 5000; /* 固件业务状态最多等待五秒再发起下一次查询。 */
    do { /* 普通查询通常立即完成，设置可能先返回 pending。 */
        if (*stop) /* 用户已请求退出。 */
            return -1; /* 不再读写眼镜。 */
        reply = dictionary_method(link, link->sync, "ReadValue"); /* 从相同加密特征读取应答。 */
        if (NULL == reply) /* 加密链路、权限或 BlueZ 查询失败。 */
            return -1; /* 不能假定采集许可已经变更。 */
        count = 0; /* 每个回复都重新提取载荷长度。 */
        data = NULL; /* 缺少合法字节数组时保持空。 */
        if (dbus_message_has_signature(reply, "ay") && dbus_message_iter_init(reply, &root)) { /* 检查返回签名。 */
            dbus_message_iter_recurse(&root, &array); /* 进入 ay 的元素序列。 */
            dbus_message_iter_get_fixed_array(&array, &data, &count); /* 获取消息内部的字节数据。 */
        }
        status = -1; /* 短帧、错误请求号或额外数据都不能作为有效应答。 */
        allowed = phase = -1; /* 只有完整的成功状态才填充字段。 */
        if (3 == count && 1 == data[0] && id == data[1] && 0 == data[2]) /* pending 只有状态和请求号。 */
            status = 1; /* 只重复读取应答，不重放请求。 */
        else if (5 == count && 0 == data[0] && id == data[1] && 0 == data[2]) { /* 成功应答额外携带许可和阶段。 */
            status = 0; /* 下方仍检查字段范围及设置是否生效。 */
            allowed = data[3]; /* 固件采集许可，零禁止、一允许。 */
            phase = data[4]; /* 固件采集状态机阶段。 */
        }
        dbus_message_unref(reply); /* 在等待下一轮前释放当前消息。 */
        if (1 != status) /* 成功与错误应答都结束轮询。 */
            break; /* 不重复读取已完成的结果。 */
        nanosleep(&delay, NULL); /* 限制轮询频率，信号打断后重查退出标志。 */
        now = recording_clock_ms(0); /* 睡眠后只读取一次当前时间。 */
    } while (!*stop && 0 <= now && now < deadline); /* 同时处理时间上限和用户取消。 */
    if (0 != status || 0 > allowed || 1 < allowed || 0 > phase || 5 < phase ||
        (0 <= capture && allowed != capture) || (0 == capture && 3 != phase)) { /* 关闭还需要确认固件已进入关闭阶段。 */
        fprintf(stderr, "OMI 采集许可未确认，状态=%d，许可=%d，阶段=%d。\n", status, allowed, phase); /* 输出已观察到的状态用于定位。 */
        return -1; /* 未确认结果时不进入收音。 */
    }
    printf("OMI 采集许可：%s，阶段=%d。\n", allowed ? "允许" : "关闭", phase); /* 用固件确认的数据展示状态。 */
    return allowed; /* 返回确认的许可供手动录音检查。 */
}

/* 作用  在订阅音频前处理配对、身份握手和采集许可。
 * 输入  连接、是否配对、采集授权选项及停止标志。
 * 输出  就绪返回 0，失败返回 -1，适用时将许可写入 link。 */
static int prepare_capture(struct ble_link *link, int pair, int capture, const volatile sig_atomic_t *stop)
{
    const uint8_t handshake = 0x36; /* 请求固件为当前连接开启加密采集会话。 */
    int paired; /* BlueZ 三态查询结果中负值表示失败。 */

    link->capture_allowed = -1; /* 旧固件不提供许可字段，不能解释为关闭。 */
    if ('\0' == link->sync[0]) { /* 旧固件没有加密特征。 */
        if (pair || 0 <= capture) { /* 避免为未知设备执行新的控制。 */
            fprintf(stderr, "该固件没有 OMI 加密采集特征，请去掉 --pair 或 --capture。\n"); /* 保留旧版运行方式。 */
            return -1; /* 错误选项不能被悄悄忽略。 */
        }
        return 0; /* 旧版继续使用原有音频订阅。 */
    }
    paired = get_boolean(link, link->device, DEVICE, "Paired"); /* 核对本机是否持有对应的配对关系。 */
    if (0 == paired && pair) { /* 只有显式授权才发起新的配对。 */
        if (0 > empty_method(link, link->device, DEVICE, "Pair")) { /* 保留 BlueZ 配对失败原因。 */
            fprintf(stderr, "OMI 配对失败。眼镜仅接受一个已绑定所有者。\n"); /* 区分断开连接与解绑。 */
            return -1; /* 不修改或清除其他设备的绑定。 */
        }
        paired = get_boolean(link, link->device, DEVICE, "Paired"); /* 复核配对确实生效。 */
    }
    if (1 != paired) { /* 无已确认的配对关系就不写加密控制。 */
        fprintf(stderr, "OMI 需要已绑定的香橙派。仅在允许切换时使用 --pair。\n"); /* 提示下一步由用户决定。 */
        return -1; /* 让调用方关闭本次连接尝试。 */
    }
    if (*stop || 0 > write_value(link, link->control, &handshake, 1)) { /* 先进入加密模式，再访问 19B10004。 */
        fprintf(stderr, "OMI 加密握手未成功，请核对绑定与 ATT MTU。\n"); /* 服务发现不代表已经加密。 */
        return -1; /* 此前还未启用采集。 */
    }
    link->capture_allowed = capture_exchange(link, -1, 1, stop); /* 加密写入证明当前连接身份并读取原许可。 */
    if (0 > link->capture_allowed) /* 只有已确认状态才进入后续操作。 */
        return -1; /* 未完成握手时不能尝试更改许可。 */
    return 0; /* 允许继续取得音频通知与实际 MTU。 */
}

/* 作用  接管 BlueZ 提供的音频通知通道。
 * 输入  已定位音频特征的 link。
 * 输出  将通知描述符及实际 MTU 放入 link，成功返回 0，失败返回 -1。 */
static int acquire_audio(struct ble_link *link)
{
    DBusMessage *reply = NULL; /* 先读取编码，再取得通知 FD。 */
    DBusMessageIter root, bytes; /* 编码回复为 ay。 */
    DBusError error; /* 解析 FD/MTU 返回值的库错误。 */
    unsigned char *codec = NULL; /* 指向消息拥有的一字节数组。 */
    int count = 0, type = 0; /* 编码长度和实际 socket 类型。 */
    socklen_t type_size = sizeof(type); /* getsockopt 的输入/输出长度。 */
    dbus_uint16_t mtu = 0; /* 只采用 BlueZ 返回值。 */
    int fd = -1; /* 从回复中提取的独立描述符。 */

    reply = dictionary_method(link, link->codec, "ReadValue"); /* 读取眼镜真实 codec。 */
    if (NULL == reply) /* 读取失败不能假设是 21。 */
        return -1; /* 终止初始化。 */
    if (!dbus_message_has_signature(reply, "ay") || !dbus_message_iter_init(reply, &root)) /* 严格检查字节数组类型。 */
        goto codec_fail; /* 清理错误回复。 */
    dbus_message_iter_recurse(&root, &bytes); /* 进入编码数组。 */
    dbus_message_iter_get_fixed_array(&bytes, &codec, &count); /* 数组数据只借用到消息释放前。 */
    if (1 != count || 21 != codec[0]) /* 当前协议只支持十进制 21。 */
        goto codec_fail; /* 不误解其他编码。 */
    dbus_message_unref(reply); /* 已完成编码核验。 */
    reply = dictionary_method(link, link->audio, "AcquireNotify"); /* 取得通知所有权并等待实际 MTU。 */
    if (NULL == reply) { /* 不支持、被其他客户端占用或握手失败。 */
        fprintf(stderr, "AcquireNotify 未成功；请关闭其他收音程序并核对 BlueZ，未绕过 MTU 检查。\n"); /* 不静默启动不安全的备用模式。 */
        return -1; /* 等待实际板端兼容性诊断。 */
    }
    dbus_error_init(&error); /* 解析错误结构独立初始化。 */
    if (!dbus_message_has_signature(reply, "hq")) { /* 先检查整组签名，避免部分取出 FD 后才发现类型错误。 */
        fprintf(stderr, "AcquireNotify 回复应为 Unix FD 加 uint16 MTU。\n"); /* 明确不兼容返回值。 */
        dbus_message_unref(reply); /* 此时没有向调用者转交任何 FD。 */
        return -1; /* 不对未知布局取参。 */
    }
    if (!dbus_message_get_args(reply, &error, DBUS_TYPE_UNIX_FD, &fd, DBUS_TYPE_UINT16, &mtu, DBUS_TYPE_INVALID)) { /* libdbus 返回的 FD 副本由调用者关闭。 */
        fprintf(stderr, "AcquireNotify 回复错误：%s\n", dbus_error_is_set(&error) ? error.message : "invalid signature"); /* 明确返回值不兼容。 */
        dbus_error_free(&error); /* 回收解析错误。 */
        dbus_message_unref(reply); /* 回收原始回复。 */
        if (0 <= fd) /* 若解析前缀已取得 FD，也必须回收。 */
            close(fd); /* 避免失败分支泄漏。 */
        return -1; /* 不使用半截结果。 */
    }
    dbus_message_unref(reply); /* 提取出的 FD 有独立所有权。 */
    link->notify_fd = fd; /* 后续失败统一由 ble_close 回收。 */
    link->mtu = mtu; /* 展示和判断均使用实际返回值。 */
    if (AUDIO_MTU_MIN > mtu) { /* 当前最大通知需要至少 166 字节 ATT MTU。 */
        fprintf(stderr, "实际 MTU=%u，小于 %u，拒绝开始收音。\n", mtu, AUDIO_MTU_MIN); /* 给出真实诊断。 */
        return -1; /* 不硬编码成 517。 */
    }
    if (0 > getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &type_size) || SOCK_SEQPACKET != type) { /* 每次 recv 必须保留一条通知的边界。 */
        fprintf(stderr, "通知 FD 不是预期的 SOCK_SEQPACKET，拒绝猜测包边界。\n"); /* 不把字节流随意当成完整 Opus 包。 */
        return -1; /* 交给兼容性检查。 */
    }
    if (0 > fcntl(fd, F_SETFD, FD_CLOEXEC)) /* 子进程不应继承蓝牙接收资源。 */
        return -1; /* 清理并报告初始化失败。 */
    printf("BLE 音频就绪：codec=21，实际 MTU=%u。连接与订阅不会自动开始录音。\n", mtu); /* 与录音授权分开显示。 */
    return 0; /* 通知 FD 可用于主循环 poll。 */
codec_fail:
    fprintf(stderr, "编码特征不是受支持的单字节 21\n"); /* 显示协议不匹配。 */
    dbus_message_unref(reply); /* 回收不兼容回复。 */
    return -1; /* 不订阅未知编码。 */
}

/* 作用  建立指定眼镜连接并按请求准备采集或撤权。
 * 输入  连接、设备地址、配对与采集选项、停止标志。
 * 输出  成功返回 0，失败返回 -1，订阅成功时 link 持有通知通道。 */
int ble_connect(struct ble_link *link, const char *address, int pair, int capture, const volatile sig_atomic_t *stop)
{
    char normalized[18] = {0}; /* BlueZ 路径使用下划线分隔的大写地址。 */
    size_t i; /* 地址字符下标。 */
    int known, connected, resolved; /* 分别记录发现、连接和服务解析结果。 */
    int64_t deadline; /* 初始化使用有限的单调截止时间。 */
    int length; /* 路径格式化长度。 */

    if (!protocol_address_valid(address)) /* 命令行解析后再次核验外部输入。 */
        return -1; /* 不生成任意对象路径。 */
    for (i = 0; i < 17; i++) /* 地址只包含已核验的十六进制和冒号。 */
        normalized[i] = ':' == address[i] ? '_' : (char)toupper((unsigned char)address[i]); /* 适配 BlueZ 路径约定。 */
    length = snprintf(link->device, sizeof(link->device), "%s/dev_%s", link->adapter, normalized); /* 明确设备和控制器。 */
    if (0 > length || sizeof(link->device) <= (size_t)length) /* 检查路径容量。 */
        return -1; /* 不尝试截断地址。 */
    known = device_known(link); /* 先查缓存，避免不必要扫描。 */
    if (0 > known) /* 总线错误不能解释为设备未发现。 */
        return -1; /* 终止初始化。 */
    if (!known) { /* 目标没有缓存时进行限时发现。 */
        if (0 > start_discovery(link)) /* 取得自己的发现会话。 */
            return -1; /* 不继续连接不存在对象。 */
        deadline = recording_clock_ms(0) + 15000; /* 首次发现最多十五秒。 */
        while (!*stop && 0 == known && recording_clock_ms(0) < deadline) { /* 条件满足才继续等待。 */
            if (!dbus_connection_read_write_dispatch(link->bus, 250)) /* 总线 I/O 等待，不使用睡眠同步。 */
                break; /* 连接失效立即离开。 */
            known = device_known(link); /* 检查目标对象是否已出现。 */
        }
        stop_discovery(link); /* 不让发现持续占用无线资源。 */
    }
    if (1 != known || *stop) { /* 未发现或用户取消都不继续连接。 */
        fprintf(stderr, "指定设备尚未发现或连接已取消，请先执行 --scan。\n"); /* 指明下一步可操作检查。 */
        return -1; /* 明确失败。 */
    }
    connected = get_boolean(link, link->device, DEVICE, "Connected"); /* 避免抢占已有连接的设备。 */
    if (0 != connected) { /* 已连接或读取失败时都不接管。 */
        fprintf(stderr, "设备已连接或状态未知，请先退出其他眼镜蓝牙程序。\n"); /* 不主动踢掉其他客户端。 */
        return -1; /* 保留其他连接。 */
    }
    link->owns_connection = 1; /* 已确认未连接，接下来只回收自己的连接尝试。 */
    if (0 > empty_method(link, link->device, DEVICE, "Connect")) /* Connect 回复之后仍需等待服务解析。 */
        return -1; /* 可能部分完成，关闭时会请求清理。 */
    deadline = recording_clock_ms(0) + 15000; /* 服务解析也有明确截止时间。 */
    resolved = 0; /* 不假设 Connect 已完成所有发现。 */
    while (!*stop && recording_clock_ms(0) < deadline) { /* 初始化允许等待属性完成。 */
        resolved = get_boolean(link, link->device, DEVICE, "ServicesResolved"); /* 读取真实解析状态。 */
        if (0 != resolved) /* 成功或真实错误都结束等待。 */
            break; /* 不反复忽略服务错误。 */
        if (!dbus_connection_read_write_dispatch(link->bus, 250)) /* 等待蓝牙服务活动。 */
            break; /* 总线失效时停止。 */
    }
    if (1 != resolved || *stop || 0 > find_characteristics(link)) /* 目标服务必须唯一且完整。 */
        return -1; /* 不订阅其他服务的音频。 */
    if (0 > prepare_capture(link, pair, capture, stop)) /* 新固件要求 CCCD 写入之前完成应用层授权握手。 */
        return -1; /* 安全握手失败时不尝试订阅。 */
    if (0 == capture) /* 撤回许可时不建立音频订阅。 */
        return capture_exchange(link, 0, 2, stop); /* 以固件停止采集的应答结束。 */
    if (0 > acquire_audio(link)) /* 先验证真实订阅和 MTU，再考虑开启采集。 */
        return -1; /* 不在音频链路未通过时打开采集。 */
    if (1 == capture) { /* 只在用户明确要求时写入开启许可。 */
        link->capture_allowed = capture_exchange(link, 1, 2, stop); /* 以固件应答为准。 */
        if (1 != link->capture_allowed) /* 超时或拒绝时不能继续手动录音。 */
            return -1; /* 清理通知资源和本次连接。 */
    }
    return 0; /* 音频链路已准备。 */
}

/* 作用  构造带响应的特征写入消息。
 * 输入  特征路径 path、数据 data 和字节数 count。
 * 输出  返回尚未发送的消息，分配或编码失败返回 NULL。 */
static DBusMessage *write_request(const char *path, const uint8_t *data, int count)
{
    DBusMessage *message = NULL; /* 控制请求由当前调用创建并释放。 */
    DBusMessageIter root, bytes, dict, entry, variant; /* 构造 ay 和 a{sv} 两个参数。 */
    const char *key = "type", *type = "request"; /* 明确使用有响应的 ATT 写入。 */
    int ok; /* 累计参数构造结果。 */

    message = dbus_message_new_method_call(BLUEZ, path, CHARACTERISTIC, "WriteValue"); /* 由调用方传入已核验的特征。 */
    if (NULL == message) /* 检查消息分配。 */
        return NULL; /* 不继续追加参数。 */
    dbus_message_iter_init_append(message, &root); /* 参数从字节数组开始。 */
    ok = dbus_message_iter_open_container(&root, DBUS_TYPE_ARRAY, "y", &bytes); /* 创建命令字节数组。 */
    ok = ok && dbus_message_iter_append_fixed_array(&bytes, DBUS_TYPE_BYTE, &data, count); /* 附加本次控制或授权载荷。 */
    ok = ok && dbus_message_iter_close_container(&root, &bytes); /* 完成 ay 参数。 */
    ok = ok && dbus_message_iter_open_container(&root, DBUS_TYPE_ARRAY, "{sv}", &dict); /* 创建写入选项。 */
    ok = ok && dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry); /* 创建 type 项。 */
    ok = ok && dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key); /* 写入选项名。 */
    ok = ok && dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "s", &variant); /* type 是字符串。 */
    ok = ok && dbus_message_iter_append_basic(&variant, DBUS_TYPE_STRING, &type); /* 选择 request。 */
    ok = ok && dbus_message_iter_close_container(&entry, &variant); /* 结束选项值。 */
    ok = ok && dbus_message_iter_close_container(&dict, &entry); /* 结束字典项。 */
    ok = ok && dbus_message_iter_close_container(&root, &dict); /* 结束选项数组。 */
    if (!ok) { /* 参数构造失败不能发送半截命令。 */
        dbus_message_unref(message); /* 释放尚未交给 call 的请求。 */
        return NULL; /* 不发送无效消息。 */
    }
    return message; /* 发送函数接管完整请求。 */
}

/* 作用  异步发出一个眼镜控制字节。
 * 输入  已连接的 link 和命令字节 command。
 * 输出  成功挂起待确认请求返回 0，不能发送返回 -1。 */
int ble_control(struct ble_link *link, uint8_t command)
{
    DBusMessage *message; /* 当前控制的单字节有响应写入。 */
    int ok; /* 总线提交是否成功。 */

    if (NULL != link->pending_control) { /* 同时只允许一个有副作用的请求在途。 */
        fprintf(stderr, "上一条控制尚未收到应答，本次未发送。\n"); /* 避免无界命令队列或不明确重发。 */
        return -1; /* 调用方保留接收并让用户稍后明确操作。 */
    }
    message = write_request(link->control, &command, 1); /* 音频控制仍只发送一个命令字节。 */
    if (NULL == message) /* 请求构造失败不能提交。 */
        return -1; /* 保留原有错误返回。 */
    ok = dbus_connection_send_with_reply(link->bus, message, &link->pending_control, 10000); /* 异步排队，继续读取音频。 */
    dbus_message_unref(message); /* 总线已经持有发送所需的引用。 */
    if (!ok || NULL == link->pending_control) /* 内存不足等未能建立在途请求。 */
        return -1; /* 不静默重复发送。 */
    link->pending_value = command; /* 保存命令字节供主循环关联应答。 */
    printf("控制 0x%02x 已提交，等待写入应答。\n", command); /* 与真实完成状态明确区分。 */
    return 0; /* 仅表示控制已进入发送队列。 */
}

/* 作用  轮询前一次异步控制写入的结果。
 * 输入  保存待处理请求的 link。
 * 输出  应答成功返回 1，尚无结果返回 0，应答失败返回 -1。 */
int ble_control_result(struct ble_link *link)
{
    DBusMessage *reply = NULL; /* 接收已经完成的异步回复。 */
    int ret = 1; /* 执行到应答路径时默认有一个成功结果。 */

    if (NULL == link->pending_control || !dbus_pending_call_get_completed(link->pending_control)) /* 未完成时不阻塞主循环。 */
        return 0; /* 音频接收继续进行。 */
    reply = dbus_pending_call_steal_reply(link->pending_control); /* 取得回复的独立引用。 */
    dbus_pending_call_unref(link->pending_control); /* 释放在途请求资源。 */
    link->pending_control = NULL; /* 允许用户发下一条明确控制。 */
    if (NULL == reply || DBUS_MESSAGE_TYPE_ERROR == dbus_message_get_type(reply)) { /* 超时和协议错误都不视为成功。 */
        fprintf(stderr, "控制应答失败：%s；结果可能不确定，不自动重发。\n", NULL == reply ? "no reply" : dbus_message_get_error_name(reply)); /* 保留有副作用请求的结果边界。 */
        ret = -1; /* 将失败报告给调用点。 */
    } else { /* 只有真实收到正常应答才显示已应答。 */
        printf("控制已收到写入应答；眼镜最终保存和工作状态仍未知。\n"); /* 不伪装设备业务完成。 */
    }
    if (NULL != reply) /* 没有回复时不能 unref 空指针。 */
        dbus_message_unref(reply); /* 释放回复引用。 */
    return ret; /* 不因控制失败隐式停止或重发录音。 */
}

/* 作用  在管理特征上写请求并读取相同序号的应答。
 * 输入  连接、请求及长度、负载缓冲及容量、长度输出地址。
 * 输出  有效回复返回固件状态并填入 payload、length，通讯失败返回 -1。 */
int ble_manage(struct ble_link *link, const uint8_t *request, int bytes, uint8_t *payload, int capacity, int *length)
{
    DBusMessage *reply; /* 每次管理读取都持有独立响应。 */
    DBusMessageIter root, array; /* 检查 ReadValue 的字节数组。 */
    const uint8_t *data; /* 只在释放 D-Bus 消息前使用。 */
    struct timespec pause = {.tv_nsec=20000000L}; /* 给固件处理队列留二十毫秒。 */
    int64_t until = recording_clock_ms(0) + 1800; /* 准备确认的固件截止为两秒。 */
    int count, status; /* 响应总长度及业务处理结果。 */
    *length = 0; /* 错误时调用者不会使用上一次回复。 */
    if (bytes < 3 || !link->sync[0] || write_value(link,link->sync,request,bytes)) /* 只能使用连接时核验过的加密管理特征。 */
        return -1; /* 返回底层 D-Bus 错误。 */
    do { /* GATT 写应答可能早于固件的持久化处理。 */
        reply = dictionary_method(link,link->sync,"ReadValue"); /* 读取同一特征。 */
        if (!reply) /* 连接中断时不能再取得该会话回执。 */
            return -1; /* 调用者保留未确认记录。 */
        count = 0; /* 非字节数组回复不能用于登记。 */
        data = NULL; /* 防止重用上次消息的地址。 */
        if (dbus_message_iter_init(reply,&root) && dbus_message_iter_get_arg_type(&root)==DBUS_TYPE_ARRAY &&
            dbus_message_iter_get_element_type(&root)==DBUS_TYPE_BYTE) { /* 先核验 D-Bus 签名。 */
            dbus_message_iter_recurse(&root,&array); /* 访问连续的字节区。 */
            dbus_message_iter_get_fixed_array(&array,&data,&count); /* 数组随 reply 释放。 */
        }
        status = 1; /* 尚未匹配本次请求时继续等待。 */
        if (count >= 3 && data[1]==request[1] && data[2]==request[2]) { /* 不把别的请求的终态当成本次结果。 */
            status = data[0]; /* 0 成功、1 处理中，其余为固件错误码。 */
            if (!status && count-3 <= capacity) { /* 先核验目标缓冲容量。 */
                memcpy(payload,data+3,(size_t)(count-3)); /* 复制负载后可以释放消息。 */
                *length=count-3; /* 由对应命令检查精确布局。 */
            } else if (!status) /* 回复长度超出此版本支持的边界。 */
                status=-1; /* 不返回被截断的状态。 */
        }
        dbus_message_unref(reply); /* 任何响应只消费一次。 */
        if (status!=1) /* 成功或固件明确拒绝时结束轮询。 */
            return status; /* 保留具体设备错误码。 */
        nanosleep(&pause,NULL); /* 等待期间登记收音线程会继续读包。 */
    } while (recording_clock_ms(0)<until); /* 有界等候，避免永久占住管理特征。 */
    errno=ETIMEDOUT; /* 客户端应核对同一会话。 */
    return -1; /* 不声称眼镜提交成功。 */
}

/* 作用  释放本程序持有的发现、通知、连接和总线资源。
 * 输入  蓝牙会话 link。
 * 输出  无返回值，已取得的资源由此回收。 */
void ble_close(struct ble_link *link)
{
    if (NULL != link->pending_control) { /* 退出时可能仍有未确定的控制结果。 */
        fprintf(stderr, "退出时控制应答尚未完成，不自动重发。\n"); /* 明确结果不确定。 */
        dbus_pending_call_cancel(link->pending_control); /* 取消本地等待，不承诺撤销已经发送的命令。 */
        dbus_pending_call_unref(link->pending_control); /* 释放等待资源。 */
        link->pending_control = NULL; /* 防止重复释放。 */
    }
    if (0 <= link->notify_fd) { /* 先释放通知所有权。 */
        close(link->notify_fd); /* 关闭 FD 会解除 AcquireNotify。 */
        link->notify_fd = -1; /* 避免重复关闭。 */
    }
    if (NULL == link->bus) /* 初始化可能在取得总线前失败。 */
        return; /* 无资源需要进一步释放。 */
    if (dbus_connection_get_is_connected(link->bus)) { /* 只有总线仍可用才发送清理方法。 */
        stop_discovery(link); /* 回收自己仍持有的发现会话。 */
        if (link->owns_connection) /* 不断开本进程没有建立的连接。 */
            empty_method(link, link->device, DEVICE, "Disconnect"); /* 不额外发送 stop，眼镜 SD 可继续录音。 */
    }
    dbus_connection_close(link->bus); /* 私有连接由创建方显式关闭。 */
    dbus_connection_unref(link->bus); /* 释放引用计数。 */
    link->bus = NULL; /* 清除已释放句柄。 */
    link->owns_connection = 0; /* 当前上下文不再拥有设备连接。 */
}
