#include <ctype.h> /* ����ַͳһΪ BlueZ ����·���еĴ�д��ʽ�� */
#include <errno.h> /* socket/close ��ϵͳ���� */
#include <fcntl.h> /* ����֪ͨ FD �Ĺرռ̳б�־�� */
#include <stdio.h> /* ��ʾ��Ϻ�ɨ������ */
#include <string.h> /* �Ƚ� UUID���ӿ����������� */
#include <sys/socket.h> /* У��֪ͨ socket �����ݰ��߽����͡� */
#include <unistd.h> /* �ر� AcquireNotify ���صľ���� */
#include "ble.h" /* ��ǰģ���˽������״̬�빫���ӿڡ� */
#include "protocol.h" /* �۾� UUID ����Сʵ�� MTU�� */
#include "recording.h" /* �õ���ʱ�����Ƴ�ʼ���ȴ�ʱ�䡣 */

#define BLUEZ "org.bluez" /* ϵͳ��������ı�׼�������� */
#define ADAPTER "org.bluez.Adapter1" /* ���ֺͿ�����״̬�ӿڡ� */
#define DEVICE "org.bluez.Device1" /* �豸���Ӻͷ�������ӿڡ� */
#define SERVICE "org.bluez.GattService1" /* �ѷ��� GATT ����ӿڡ� */
#define CHARACTERISTIC "org.bluez.GattCharacteristic1" /* GATT ������д�ӿڡ� */
#define PROPERTIES "org.freedesktop.DBus.Properties" /* ��׼���Զ�ȡ�ӿڡ� */

static DBusMessage *call(struct ble_link *link, DBusMessage *message)
{
    DBusError error; /* ���ߴ�����ͨ�� errno ���͡� */
    DBusMessage *reply = NULL; /* �ɹ����ɵ��õ��ͷŷ�����Ϣ�� */

    if (NULL == message) { /* ��Ϣ�������װʧ�ܲ��ܼ������͡� */
        fprintf(stderr, "D-Bus ��Ϣ�ڴ治��\n"); /* ������ȷ�ĳ�ʼ��ʧ��ԭ�� */
        return NULL; /* ��α��ջظ��� */
    }
    dbus_error_init(&error); /* ����Ҫ���ʼ��������� */
    reply = dbus_connection_send_with_reply_and_block(link->bus, message, 10000, &error); /* ��ʼ��/��Ƶ���Ƶȴ�����Ϊʮ�롣 */
    dbus_message_unref(message); /* ������Ϣ������Ȩ�ڴ�ͳһ�ͷš� */
    if (dbus_error_is_set(&error)) { /* ���������������� D-Bus API�� */
        fprintf(stderr, "BlueZ: %s: %s\n", error.name, error.message); /* ������ʵ���󣬲���Ĭ�л�����ͨ���� */
        dbus_error_free(&error); /* �ͷŴ������ġ� */
    }
    return reply; /* NULL ��ʾ����û�гɹ��ظ��� */
}

static DBusMessage *simple_call(struct ble_link *link, const char *path, const char *interface, const char *method)
{
    return call(link, dbus_message_new_method_call(BLUEZ, path, interface, method)); /* ֻ���ڵ�ǰ BlueZ ģ����޲��������� */
}

static int empty_method(struct ble_link *link, const char *path, const char *interface, const char *method)
{
    DBusMessage *reply = simple_call(link, path, interface, method); /* ��ȡ��׼�ղ������ý���� */

    if (NULL == reply) /* ��ʱ��Ȩ�޻��豸ʧ�ܾ����ܵ��ɳɹ��� */
        return -1; /* �ϲ���������� */
    dbus_message_unref(reply); /* �ͷųɹ��ظ��� */
    return 0; /* �����ѻظ���ҵ���������ʵ��״̬Ϊ׼�� */
}

static int get_boolean(struct ble_link *link, const char *path, const char *interface, const char *name)
{
    DBusMessage *message = NULL, *reply = NULL; /* ��ǰ���ö�ռ������ͻظ��� */
    DBusMessageIter iter, value; /* ����ͨ�� variant ���ء� */
    dbus_bool_t enabled = FALSE; /* ȱ����Ч����ֵʱĬ�ϲ����������� */
    int result = -1; /* ʧ���� false �������֡� */

    message = dbus_message_new_method_call(BLUEZ, path, PROPERTIES, "Get"); /* ׼����ȡָ���ӿڵ����ԡ� */
    if (NULL == message) /* ������ NULL ��Ϣ׷�Ӳ����� */
        return -1; /* ������Դʧ�ܡ� */
    if (!dbus_message_append_args(message, DBUS_TYPE_STRING, &interface, DBUS_TYPE_STRING, &name, DBUS_TYPE_INVALID)) { /* �� ss ǩ��д��ӿں��������� */
        dbus_message_unref(message); /* ʧ��ʱ�ͷ���δ���͵���Ϣ�� */
        return -1; /* �����Ͱ�ز����� */
    }
    reply = call(link, message); /* call �ӹ�������ͷš� */
    if (NULL == reply) /* ���񲻿ɴ�����Զ�ȡʧ�ܡ� */
        return -1; /* ����ʧ�ܽ���Ϊ false�� */
    if (dbus_message_has_signature(reply, "v") && dbus_message_iter_init(reply, &iter)) { /* �ظ�������һ�� variant�� */
        dbus_message_iter_recurse(&iter, &value); /* ����ʵ������ֵ�� */
        if (DBUS_TYPE_BOOLEAN == dbus_message_iter_get_arg_type(&value)) { /* ������ͺ����д�벼�������� */
            dbus_message_iter_get_basic(&value, &enabled); /* ȡ�����Կ��ա� */
            result = enabled ? 1 : 0; /* true �� false �ֱ�ӳ��Ϊ 1 �� 0�� */
        }
    }
    dbus_message_unref(reply); /* ���������ý������ͷ���Ϣ�� */
    return result; /* ��ȡʧ�ܷ��� -1�� */
}

static int property(DBusMessageIter interfaces, const char *interface, const char *name, DBusMessageIter *result)
{
    DBusMessageIter items, entry, props, item, variant; /* ����ȡ a{sa{sv}}�������ʵ������ڲ��ֶΡ� */
    const char *key = NULL; /* �ַ���ֻ��ԭ��Ϣ�����ڼ���Ч�� */

    if (DBUS_TYPE_ARRAY != dbus_message_iter_get_arg_type(&interfaces)) /* ����ӿ��б�����Ϊ���顣 */
        return 0; /* ���ڴ��������ϵݹ顣 */
    dbus_message_iter_recurse(&interfaces, &items); /* ����ӿ��ֵ䡣 */
    while (DBUS_TYPE_DICT_ENTRY == dbus_message_iter_get_arg_type(&items)) { /* ����ӿڲ��ҡ� */
        dbus_message_iter_recurse(&items, &entry); /* ȡ�ýӿ����������ֵ䡣 */
        dbus_message_iter_get_basic(&entry, &key); /* GetManagedObjects ǩ�����ɵ��õ���顣 */
        dbus_message_iter_next(&entry); /* �Ƶ��ýӿڵ��������顣 */
        if (!strcmp(key, interface)) { /* ֻ��ȡָ���ӿڡ� */
            dbus_message_iter_recurse(&entry, &props); /* ���������ֵ䡣 */
            while (DBUS_TYPE_DICT_ENTRY == dbus_message_iter_get_arg_type(&props)) { /* �����������ԡ� */
                dbus_message_iter_recurse(&props, &item); /* ȡ���������� variant�� */
                dbus_message_iter_get_basic(&item, &key); /* ��ȡ��ǰ�������� */
                dbus_message_iter_next(&item); /* �ƶ��� variant�� */
                if (!strcmp(key, name)) { /* ֻ���ؾ�ȷƥ������ԡ� */
                    dbus_message_iter_recurse(&item, &variant); /* ȡ�� variant �е���ʵ���͡� */
                    *result = variant; /* ���ƹ���������ֵ����Ϣ���ɵ��÷����С� */
                    return 1; /* ��ʾ�ҵ������ԡ� */
                }
                dbus_message_iter_next(&props); /* ������һ���ԡ� */
            }
        }
        dbus_message_iter_next(&items); /* ������һ�ӿڡ� */
    }
    return 0; /* ����δ�ṩ�������ԡ� */
}

static const char *string_property(DBusMessageIter interfaces, const char *interface, const char *name)
{
    DBusMessageIter value; /* ָ�����Ե�ʵ��ֵ�� */
    const char *text = NULL; /* ȱ�ٻ����Ͳ���ʱ���� NULL�� */
    int type; /* �ַ����Ͷ���·�����ɰ� const char * ��ȡ�� */

    if (!property(interfaces, interface, name, &value)) /* ��ȷ������ȷʵ���ڡ� */
        return NULL; /* ����ȱʧֵ���ɿ��ַ����� */
    type = dbus_message_iter_get_arg_type(&value); /* ��ȡ���ͱ�ʶ�� */
    if (DBUS_TYPE_STRING != type && DBUS_TYPE_OBJECT_PATH != type) /* ֻ�����������ı����͡� */
        return NULL; /* �������� get_basic д�롣 */
    dbus_message_iter_get_basic(&value, &text); /* ����ԭ��Ϣ�е�ֻ���ı��� */
    return text; /* ���õ������ͷ�ԭ��Ϣǰʹ�á� */
}

static DBusMessage *objects(struct ble_link *link, DBusMessageIter *items)
{
    DBusMessage *reply = simple_call(link, "/", "org.freedesktop.DBus.ObjectManager", "GetManagedObjects"); /* ��ȡ�������豸���ա� */
    DBusMessageIter root; /* �ظ����������顣 */

    if (NULL == reply) /* ���ߵ���ʧ�ܡ� */
        return NULL; /* ���÷����ü��������� */
    if (!dbus_message_has_signature(reply, "a{oa{sa{sv}}}") || !dbus_message_iter_init(reply, &root)) { /* ����ǩ�������ڲ�������֤�� */
        fprintf(stderr, "GetManagedObjects �ظ�ǩ��������\n"); /* ���²�δ֪���֡� */
        dbus_message_unref(reply); /* �ͷŴ���ظ��� */
        return NULL; /* ����������Ϊ��ȷ���� */
    }
    dbus_message_iter_recurse(&root, items); /* ��������ֵ䡣 */
    return reply; /* ���÷�������Ϻ��ͷš� */
}

static const char *object_fields(DBusMessageIter item, DBusMessageIter *interfaces)
{
    DBusMessageIter fields; /* ��ǰ�ֵ����еĶ���·���ͽӿ����顣 */
    const char *path = NULL; /* ·���ı���ԭ��Ϣ���С� */

    dbus_message_iter_recurse(&item, &fields); /* ǩ���Ѿ���֤���Ƕ����ֵ�� */
    dbus_message_iter_get_basic(&fields, &path); /* ��ȡ����·���� */
    dbus_message_iter_next(&fields); /* �Ƶ��ӿ��ֵ����顣 */
    *interfaces = fields; /* ��ֻ����ͼ�����������Խ����� */
    return path; /* ��Ϣ�ͷ�ǰ·����Ч�� */
}

static int device_known(struct ble_link *link)
{
    DBusMessageIter items, interfaces; /* ����ͽӿڱ���λ�á� */
    DBusMessage *reply = objects(link, &items); /* ��ȡ��ǰ�����е�Ŀ���豸�� */
    const char *path; /* ��ǰ����·���� */
    int found = 0; /* ��������ʧ�ܽ���Ϊ�Ѿ����֡� */

    if (NULL == reply) /* �޷���ȡ�豸�б��� */
        return -1; /* �����ӳ�ʼ����ֹ�� */
    while (DBUS_TYPE_DICT_ENTRY == dbus_message_iter_get_arg_type(&items)) { /* �������� */
        path = object_fields(items, &interfaces); /* ��ȡ���ֵ�·���ͽӿڡ� */
        if (!strcmp(path, link->device) && NULL != string_property(interfaces, DEVICE, "Address")) /* ��ȷƥ��ָ���������ϵ��豸���� */
            found = 1; /* ����ͬ���豸�����ӡ� */
        dbus_message_iter_next(&items); /* �ƶ�����һ���� */
    }
    dbus_message_unref(reply); /* ���н����ı���ȡ������ */
    return found; /* ����Ŀ���Ƿ���ڡ� */
}

static int start_discovery(struct ble_link *link)
{
    DBusMessage *message = NULL, *reply = NULL; /* ���ֹ�������������ظ��� */
    DBusMessageIter root, dict, entry, variant; /* ���� Transport=le �� a{sv}�� */
    const char *key = "Transport", *value = "le"; /* ֻ���� BLE������������������ѯ�� */
    int ok; /* �ۼ���Ϣ�������� */

    message = dbus_message_new_method_call(BLUEZ, link->adapter, ADAPTER, "SetDiscoveryFilter"); /* Ϊ���ͻ������÷��������� */
    if (NULL == message) /* �����Ϣ���䡣 */
        return -1; /* ������׷�Ӳ����� */
    dbus_message_iter_init_append(message, &root); /* ��ʼ������д��λ�á� */
    ok = dbus_message_iter_open_container(&root, DBUS_TYPE_ARRAY, "{sv}", &dict); /* �����������ֵ䡣 */
    ok = ok && dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry); /* ���� Transport � */
    ok = ok && dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key); /* д���������� */
    ok = ok && dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "s", &variant); /* д���ַ��� variant�� */
    ok = ok && dbus_message_iter_append_basic(&variant, DBUS_TYPE_STRING, &value); /* ѡ�� LE ���䡣 */
    ok = ok && dbus_message_iter_close_container(&entry, &variant); /* ��������ֵ�� */
    ok = ok && dbus_message_iter_close_container(&dict, &entry); /* �����ֵ�� */
    ok = ok && dbus_message_iter_close_container(&root, &dict); /* �����������ֵ䡣 */
    if (!ok) { /* �ڴ治�㲻�ܷ��Ͱ빹����Ϣ�� */
        dbus_message_unref(message); /* �ͷ������Ѹ��Ӳ����� */
        return -1; /* �����ʼ��ʧ�ܡ� */
    }
    reply = call(link, message); /* �� BlueZ Ӧ�ù������� */
    if (NULL == reply) /* ����������֧�ֻ�Ȩ��ʧ�ܡ� */
        return -1; /* ����Ĭ�ı䷢�����͡� */
    dbus_message_unref(reply); /* ���չ������ظ��� */
    if (0 > empty_method(link, link->adapter, ADAPTER, "StartDiscovery")) /* ��ȡ�����̵ķ��ֻỰ�� */
        return -1; /* û�лỰ�Ͳ�ִ�� StopDiscovery�� */
    link->discovering = 1; /* ֻ��¼�Լ���ȡ�õķ�����Դ�� */
    return 0; /* ɨ���Ѿ������� */
}

static void stop_discovery(struct ble_link *link)
{
    if (link->discovering) { /* ���ͷ��Լ��ķ��ֻỰ�� */
        empty_method(link, link->adapter, ADAPTER, "StopDiscovery"); /* ʧ�ܻ���ʾ��ʵ���ߴ��� */
        link->discovering = 0; /* ���߹ر�Ҳ����ջỰ�����ظ��ͷš� */
    }
}

static int compatible(DBusMessageIter interfaces)
{
    DBusMessageIter value, items; /* �豸����е� UUID ���顣 */
    const char *uuid, *name; /* ֻ��ȡԭ�ظ��е��ı��� */

    name = string_property(interfaces, DEVICE, "Name"); /* �������ڼ��ݵ�ǰ�̼��㲥�� */
    if (NULL != name && !strcmp(name, "OMI Glass")) /* ������ɨ��չʾ������Ϊ�����������ݡ� */
        return 1; /* �����������ϸ�������� codec�� */
    if (!property(interfaces, DEVICE, "UUIDs", &value) || DBUS_TYPE_ARRAY != dbus_message_iter_get_arg_type(&value)) /* û�� UUID �б�ʱ���ܰ�����ƥ�䡣 */
        return 0; /* ����ʾ�޹��豸�� */
    dbus_message_iter_recurse(&value, &items); /* ���� UUID �ַ������顣 */
    while (DBUS_TYPE_STRING == dbus_message_iter_get_arg_type(&items)) { /* ��һ�ȽϷ��� */
        dbus_message_iter_get_basic(&items, &uuid); /* ��ȡ��ǰ UUID�� */
        if (!strcmp(uuid, GLASS_SERVICE)) /* ��������֪�۾����� */
            return 1; /* ������ʾ��ɨ���ѡ�� */
        dbus_message_iter_next(&items); /* �鿴��һ UUID�� */
    }
    return 0; /* û�м��ݵĹ����Ϣ�� */
}

int ble_open(struct ble_link *link, const char *adapter)
{
    DBusError error; /* ϵͳ�������Ӵ��� */
    int length; /* ����·����ʽ������� */
    size_t i; /* ��� hci ��������֡� */

    memset(link, 0, sizeof(*link)); /* ֻ�ڴ�������ǰ��ʼ��һ��״̬�� */
    link->notify_fd = -1; /* FD 0 Ҳ������Ч��δȡ��ʱ����Ϊ -1�� */
    if (strncmp(adapter, "hci", 3) || '\0' == adapter[3]) /* ���ƿ���������Ϊ hci �����֡� */
        return -1; /* ���������ַ�������ɶ���·���� */
    for (i = 3; '\0' != adapter[i]; i++) /* ����ʣ���ַ��� */
        if (!isdigit((unsigned char)adapter[i])) /* ������б�ܵ�·���ַ��� */
            return -1; /* ����������Ҫ������ǰ������ */
    length = snprintf(link->adapter, sizeof(link->adapter), "/org/bluez/%s", adapter); /* �����û�ѡ��λ HCI�� */
    if (0 > length || sizeof(link->adapter) <= (size_t)length) /* ���·�������� */
        return -1; /* ��ʹ�ýض�·���� */
    dbus_error_init(&error); /* ��ʼ������ṹ�� */
    link->bus = dbus_bus_get_private(DBUS_BUS_SYSTEM, &error); /* ���̶߳�ռϵͳ�������ӡ� */
    if (NULL == link->bus) { /* ϵͳ�����Ȩ�޲����á� */
        fprintf(stderr, "D-Bus: %s\n", dbus_error_is_set(&error) ? error.message : "connection failed"); /* ʹ�ÿ�������ݡ� */
        dbus_error_free(&error); /* ����δ����ʱ free Ҳ��ȫ�� */
        return -1; /* ����װ�����Ѿ����� */
    }
    dbus_connection_set_exit_on_disconnect(link->bus, FALSE); /* ���߶Ͽ��ɳ�����������ֱ����ֹ���̡� */
    if (1 != get_boolean(link, link->adapter, ADAPTER, "Powered")) { /* �����ȡ����ʵ�Ŀ���״̬�� */
        fprintf(stderr, "�����������û�δ���������� bluetoothctl show / power on\n"); /* ���Զ��ı���Ի�ϵͳ��ȫ���á� */
        return -1; /* ������ͳһ�ر��Ѵ����ߡ� */
    }
    return 0; /* ����ʾ�����������߳�ʼ���ɹ��� */
}

int ble_scan(struct ble_link *link, unsigned int seconds, const volatile sig_atomic_t *stop)
{
    DBusMessageIter items, interfaces; /* ɨ����������������ա� */
    DBusMessage *reply = NULL; /* ���й��������ı��� */
    const char *address, *name, *adapter; /* �����豸���ԡ� */
    int64_t deadline = recording_clock_ms(0) + (int64_t)seconds * 1000; /* ���õ���ʱ����ʱ�� */
    unsigned int count = 0; /* ʵ��չʾ�ļ��ݺ�ѡ���� */

    if (0 > start_discovery(link)) /* ���𱾿ͻ��˵� LE ���֡� */
        return -1; /* ����ʧ�ܺ�չʾ�ɳɹ�ɨ�衣 */
    printf("ɨ�� BLE �۾���� %u �롭��\n", seconds); /* ͨ�� SSH ��ʾ��ǰ�׶Ρ� */
    while (!*stop && recording_clock_ms(0) < deadline) /* �źſ�����ǰ����ɨ�衣 */
        if (!dbus_connection_read_write_dispatch(link->bus, 200)) /* ʹ������ I/O �ȴ�������ת�� */
            break; /* ����ʧЧʱ�뿪�ȴ��� */
    stop_discovery(link); /* չʾ���ǰ�ͷ��Լ��ķ��ֻỰ�� */
    reply = objects(link, &items); /* ��ȡɨ��ͻ����γɵ����տ��ա� */
    if (NULL == reply) /* ��ȡʧ�ܲ��ܼ��������� */
        return -1; /* �������б���ʧ�ܡ� */
    while (DBUS_TYPE_DICT_ENTRY == dbus_message_iter_get_arg_type(&items)) { /* ÿ���豸���չʾһ�Ρ� */
        object_fields(items, &interfaces); /* ��ȡ�ö���Ľӿ��б��� */
        adapter = string_property(interfaces, DEVICE, "Adapter"); /* �������ʱ�޶���Դ�� */
        address = string_property(interfaces, DEVICE, "Address"); /* �û��ݴ���ȷѡ��Ŀ�ꡣ */
        name = string_property(interfaces, DEVICE, "Name"); /* �豸���ƿ��ܲ����ڡ� */
        if (NULL != adapter && !strcmp(adapter, link->adapter) && NULL != address && compatible(interfaces)) { /* ֻ��ʾ��ǰ�������ļ��ݺ�ѡ�� */
            printf("%s  %s\n", address, NULL == name ? "(unnamed)" : name); /* ��ַֻ�ڱ����ն���ʾ�����Զ��ϴ��� */
            count++; /* �ۼ���չʾ�豸�� */
        }
        dbus_message_iter_next(&items); /* ������һ���� */
    }
    dbus_message_unref(reply); /* ɨ�����Բ���ʹ�ú��ͷš� */
    printf("���ݺ�ѡ��%u������ BlueZ ���棬����ʱ�������º��顣\n", count); /* ���ѻ�������������֤���� */
    return 0; /* ɨ��������ɣ��������Ѿ����ӡ� */
}

static int find_characteristics(struct ble_link *link)
{
    DBusMessageIter items, interfaces, saved; /* ���α���ͬһ������ա� */
    DBusMessage *reply = objects(link, &items); /* ������������Ѿ�������Ŀ���豸�� */
    const char *path, *uuid, *parent; /* ��ǰ����/�������ԡ� */
    char service[512] = {0}; /* ��¼��ȷ��Ŀ�����·���� */
    unsigned int services = 0, audio = 0, codec = 0, control = 0; /* �ܾ��ظ� UUID ���µ����塣 */

    if (NULL == reply) /* ���ߵ���ʧ�ܡ� */
        return -1; /* ���������ӳ�ʼ���� */
    saved = items; /* ��������λ�ã����ڶ��α����� */
    while (DBUS_TYPE_DICT_ENTRY == dbus_message_iter_get_arg_type(&items)) { /* ��һ�ζ�λĿ����� */
        path = object_fields(items, &interfaces); /* ��ǰ����·����ӿڡ� */
        uuid = string_property(interfaces, SERVICE, "UUID"); /* ֻ�з��������ṩ��Ӧ���ԡ� */
        parent = string_property(interfaces, SERVICE, "Device"); /* �����������ָ���豸�� */
        if (NULL != uuid && NULL != parent && !strcmp(uuid, GLASS_SERVICE) && !strcmp(parent, link->device)) { /* ��ȷƥ��������ݡ� */
            if (sizeof(service) <= strlen(path)) /* ����·�����ضϡ� */
                goto fail; /* �����ݶ�����Ҫ��ȷʧ�ܡ� */
            strcpy(service, path); /* ���Ⱥ���󱣴���Ϣ����Ҫʹ�õ�·���� */
            services++; /* ���ͬ������������ѡ�� */
        }
        dbus_message_iter_next(&items); /* �鿴��һ���� */
    }
    if (1 != services) /* �����ҵ�Ψһ�۾����� */
        goto fail; /* ȱ�ٻ��ظ���������ܶ��ġ� */
    items = saved; /* ���������²��Ҹ÷���������� */
    while (DBUS_TYPE_DICT_ENTRY == dbus_message_iter_get_arg_type(&items)) { /* �ڶ���ƥ�������̶������� */
        path = object_fields(items, &interfaces); /* ȡ�õ�ǰ�����ֶΡ� */
        uuid = string_property(interfaces, CHARACTERISTIC, "UUID"); /* ��ǰ������Э�� UUID�� */
        parent = string_property(interfaces, CHARACTERISTIC, "Service"); /* ��ȷ���������� */
        if (NULL != uuid && NULL != parent && !strcmp(parent, service)) { /* ���������������е�ͬ�������� */
            if (sizeof(link->audio) <= strlen(path)) /* ����·������������ͬ�� */
                goto fail; /* ��ֹ�ض϶���·���� */
            if (!strcmp(uuid, GLASS_AUDIO)) { /* ʶ����Ƶ֪ͨ�� */
                strcpy(link->audio, path); /* ������У��·���� */
                audio++; /* ͳ��Ψһ�ԡ� */
            } else if (!strcmp(uuid, GLASS_CODEC)) { /* ʶ������ȡ�ӿڡ� */
                strcpy(link->codec, path); /* ������У��·���� */
                codec++; /* ͳ��Ψһ�ԡ� */
            } else if (!strcmp(uuid, GLASS_CONTROL)) { /* ʶ�����д��ӿڡ� */
                strcpy(link->control, path); /* ������У��·���� */
                control++; /* ͳ��Ψһ�ԡ� */
            }
        }
        dbus_message_iter_next(&items); /* ������������������ */
    }
    dbus_message_unref(reply); /* ����·�����Ѹ��ơ� */
    return 1 == audio && 1 == codec && 1 == control ? 0 : -1; /* ���߱��������һ�Ρ� */
fail:
    fprintf(stderr, "�۾�����/����ȱʧ���ظ���·������\n"); /* ����δ֪Э��������ա� */
    dbus_message_unref(reply); /* ʧ��Ҳ�ͷŶ�����ա� */
    return -1; /* �����󽻸����������� */
}

static DBusMessage *dictionary_method(struct ble_link *link, const char *path, const char *method)
{
    DBusMessage *message = dbus_message_new_method_call(BLUEZ, path, CHARACTERISTIC, method); /* ����ֻ����ѡ���ֵ�ķ����� */
    DBusMessageIter root, options; /* ReadValue/AcquireNotify ����Ҫ a{sv}�� */

    if (NULL == message) /* �����䡣 */
        return NULL; /* ���Կ�������������� */
    dbus_message_iter_init_append(message, &root); /* �ӵ�һ��������ʼд�롣 */
    if (!dbus_message_iter_open_container(&root, DBUS_TYPE_ARRAY, "{sv}", &options) ||
        !dbus_message_iter_close_container(&root, &options)) { /* ����Ϸ����ֵ䣬��α�� server-only MTU�� */
        dbus_message_unref(message); /* ���չ���ʧ�ܵ����� */
        return NULL; /* ��ʽ����ʧ�ܡ� */
    }
    return call(link, message); /* call �ӹ����󣬵��õ���лظ��� */
}

static int acquire_audio(struct ble_link *link)
{
    DBusMessage *reply = NULL; /* �ȶ�ȡ���룬��ȡ��֪ͨ FD�� */
    DBusMessageIter root, bytes; /* ����ظ�Ϊ ay�� */
    DBusError error; /* ���� FD/MTU ����ֵ�Ŀ���� */
    unsigned char *codec = NULL; /* ָ����Ϣӵ�е�һ�ֽ����顣 */
    int count = 0, type = 0; /* ���볤�Ⱥ�ʵ�� socket ���͡� */
    socklen_t type_size = sizeof(type); /* getsockopt ������/������ȡ� */
    dbus_uint16_t mtu = 0; /* ֻ���� BlueZ ����ֵ�� */
    int fd = -1; /* �ӻظ�����ȡ�Ķ����������� */

    reply = dictionary_method(link, link->codec, "ReadValue"); /* ��ȡ�۾���ʵ codec�� */
    if (NULL == reply) /* ��ȡʧ�ܲ��ܼ����� 21�� */
        return -1; /* ��ֹ��ʼ���� */
    if (!dbus_message_has_signature(reply, "ay") || !dbus_message_iter_init(reply, &root)) /* �ϸ����ֽ��������͡� */
        goto codec_fail; /* ��������ظ��� */
    dbus_message_iter_recurse(&root, &bytes); /* ����������顣 */
    dbus_message_iter_get_fixed_array(&bytes, &codec, &count); /* ��������ֻ���õ���Ϣ�ͷ�ǰ�� */
    if (1 != count || 21 != codec[0]) /* ��ǰЭ��ֻ֧��ʮ���� 21�� */
        goto codec_fail; /* ������������롣 */
    dbus_message_unref(reply); /* ����ɱ�����顣 */
    reply = dictionary_method(link, link->audio, "AcquireNotify"); /* ȡ��֪ͨ����Ȩ���ȴ�ʵ�� MTU�� */
    if (NULL == reply) { /* ��֧�֡��������ͻ���ռ�û�����ʧ�ܡ� */
        fprintf(stderr, "AcquireNotify δ�ɹ�����ر������������򲢺˶� BlueZ��δ�ƹ� MTU ��顣\n"); /* ����Ĭ��������ȫ�ı���ģʽ�� */
        return -1; /* �ȴ�ʵ�ʰ�˼�������ϡ� */
    }
    dbus_error_init(&error); /* ��������ṹ������ʼ���� */
    if (!dbus_message_has_signature(reply, "hq")) { /* �ȼ������ǩ�������ⲿ��ȡ�� FD ��ŷ������ʹ��� */
        fprintf(stderr, "AcquireNotify �ظ�ӦΪ Unix FD �� uint16 MTU��\n"); /* ��ȷ�����ݷ���ֵ�� */
        dbus_message_unref(reply); /* ��ʱû���������ת���κ� FD�� */
        return -1; /* ����δ֪����ȡ�Ρ� */
    }
    if (!dbus_message_get_args(reply, &error, DBUS_TYPE_UNIX_FD, &fd, DBUS_TYPE_UINT16, &mtu, DBUS_TYPE_INVALID)) { /* libdbus ���ص� FD �����ɵ����߹رա� */
        fprintf(stderr, "AcquireNotify �ظ�����%s\n", dbus_error_is_set(&error) ? error.message : "invalid signature"); /* ��ȷ����ֵ�����ݡ� */
        dbus_error_free(&error); /* ���ս������� */
        dbus_message_unref(reply); /* ����ԭʼ�ظ��� */
        if (0 <= fd) /* ������ǰ׺��ȡ�� FD��Ҳ������ա� */
            close(fd); /* ����ʧ�ܷ�֧й©�� */
        return -1; /* ��ʹ�ð�ؽ���� */
    }
    dbus_message_unref(reply); /* ��ȡ���� FD �ж�������Ȩ�� */
    link->notify_fd = fd; /* ����ʧ��ͳһ�� ble_close ���ա� */
    link->mtu = mtu; /* չʾ���жϾ�ʹ��ʵ�ʷ���ֵ�� */
    if (AUDIO_MTU_MIN > mtu) { /* ��ǰ���֪ͨ��Ҫ���� 166 �ֽ� ATT MTU�� */
        fprintf(stderr, "ʵ�� MTU=%u��С�� %u���ܾ���ʼ������\n", mtu, AUDIO_MTU_MIN); /* ������ʵ��ϡ� */
        return -1; /* ��Ӳ����� 517�� */
    }
    if (0 > getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &type_size) || SOCK_SEQPACKET != type) { /* ÿ�� recv ���뱣��һ��֪ͨ�ı߽硣 */
        fprintf(stderr, "֪ͨ FD ����Ԥ�ڵ� SOCK_SEQPACKET���ܾ��²���߽硣\n"); /* �����ֽ������⵱������ Opus ���� */
        return -1; /* ���������Լ�顣 */
    }
    if (0 > fcntl(fd, F_SETFD, FD_CLOEXEC)) /* �ӽ��̲�Ӧ�̳�����������Դ�� */
        return -1; /* �����������ʼ��ʧ�ܡ� */
    printf("BLE ��Ƶ������codec=21��ʵ�� MTU=%u�������붩�Ĳ����Զ���ʼ¼����\n", mtu); /* ��¼����Ȩ�ֿ���ʾ�� */
    return 0; /* ֪ͨ FD ��������ѭ�� poll�� */
codec_fail:
    fprintf(stderr, "��������������֧�ֵĵ��ֽ� 21\n"); /* ��ʾЭ�鲻ƥ�䡣 */
    dbus_message_unref(reply); /* ���ղ����ݻظ��� */
    return -1; /* ������δ֪���롣 */
}

int ble_connect(struct ble_link *link, const char *address, const volatile sig_atomic_t *stop)
{
    char normalized[18] = {0}; /* BlueZ ·��ʹ���»��߷ָ��Ĵ�д��ַ�� */
    size_t i; /* ��ַ�ַ��±ꡣ */
    int known, connected, resolved; /* �ֱ��¼���֡����Ӻͷ����������� */
    int64_t deadline; /* ��ʼ��ʹ�����޵ĵ�����ֹʱ�䡣 */
    int length; /* ·����ʽ�����ȡ� */

    if (!protocol_address_valid(address)) /* �����н������ٴκ����ⲿ���롣 */
        return -1; /* �������������·���� */
    for (i = 0; i < 17; i++) /* ��ַֻ�����Ѻ����ʮ�����ƺ�ð�š� */
        normalized[i] = ':' == address[i] ? '_' : (char)toupper((unsigned char)address[i]); /* ���� BlueZ ·��Լ���� */
    length = snprintf(link->device, sizeof(link->device), "%s/dev_%s", link->adapter, normalized); /* ��ȷ�豸�Ϳ������� */
    if (0 > length || sizeof(link->device) <= (size_t)length) /* ���·�������� */
        return -1; /* �����Խضϵ�ַ�� */
    known = device_known(link); /* �Ȳ黺�棬���ⲻ��Ҫɨ�衣 */
    if (0 > known) /* ���ߴ����ܽ���Ϊ�豸δ���֡� */
        return -1; /* ��ֹ��ʼ���� */
    if (!known) { /* Ŀ��û�л���ʱ������ʱ���֡� */
        if (0 > start_discovery(link)) /* ȡ���Լ��ķ��ֻỰ�� */
            return -1; /* ���������Ӳ����ڶ��� */
        deadline = recording_clock_ms(0) + 15000; /* �״η������ʮ���롣 */
        while (!*stop && 0 == known && recording_clock_ms(0) < deadline) { /* ��������ż����ȴ��� */
            if (!dbus_connection_read_write_dispatch(link->bus, 250)) /* ���� I/O �ȴ�����ʹ��˯��ͬ���� */
                break; /* ����ʧЧ�����뿪�� */
            known = device_known(link); /* ���Ŀ������Ƿ��ѳ��֡� */
        }
        stop_discovery(link); /* ���÷��ֳ���ռ��������Դ�� */
    }
    if (1 != known || *stop) { /* δ���ֻ��û�ȡ�������������ӡ� */
        fprintf(stderr, "ָ���豸��δ���ֻ�������ȡ��������ִ�� --scan��\n"); /* ָ����һ���ɲ�����顣 */
        return -1; /* ��ȷʧ�ܡ� */
    }
    connected = get_boolean(link, link->device, DEVICE, "Connected"); /* ������ռ�������ӵ��豸�� */
    if (0 != connected) { /* �����ӻ��ȡʧ��ʱ�����ӹܡ� */
        fprintf(stderr, "�豸�����ӻ�״̬δ֪�������˳������۾���������\n"); /* �������ߵ������ͻ��ˡ� */
        return -1; /* �����������ӡ� */
    }
    link->owns_connection = 1; /* ��ȷ��δ���ӣ�������ֻ�����Լ������ӳ��ԡ� */
    if (0 > empty_method(link, link->device, DEVICE, "Connect")) /* Connect �ظ�֮������ȴ���������� */
        return -1; /* ���ܲ�����ɣ��ر�ʱ������������ */
    deadline = recording_clock_ms(0) + 15000; /* �������Ҳ����ȷ��ֹʱ�䡣 */
    resolved = 0; /* ������ Connect ��������з��֡� */
    while (!*stop && recording_clock_ms(0) < deadline) { /* ��ʼ�������ȴ�������ɡ� */
        resolved = get_boolean(link, link->device, DEVICE, "ServicesResolved"); /* ��ȡ��ʵ����״̬�� */
        if (0 != resolved) /* �ɹ�����ʵ���󶼽����ȴ��� */
            break; /* ���������Է������ */
        if (!dbus_connection_read_write_dispatch(link->bus, 250)) /* �ȴ����������� */
            break; /* ����ʧЧʱֹͣ�� */
    }
    if (1 != resolved || *stop || 0 > find_characteristics(link)) /* Ŀ��������Ψһ�������� */
        return -1; /* �����������������Ƶ�� */
    return acquire_audio(link); /* ��������벢ȡ����ʵ MTU ��֪ͨ FD�� */
}

int ble_control(struct ble_link *link, uint8_t command)
{
    DBusMessage *message = NULL; /* ���������ɵ�ǰ���ô������ͷš� */
    DBusMessageIter root, bytes, dict, entry, variant; /* ���� ay �� a{sv} ���������� */
    const uint8_t *data = &command; /* �̶����� API ��Ҫ�ֽ�ָ��ĵ�ַ�� */
    const char *key = "type", *type = "request"; /* ��ȷʹ������Ӧ�� ATT д�롣 */
    int ok; /* �ۼƲ����������� */

    if (NULL != link->pending_control) { /* ͬʱֻ����һ���и����õ�������;�� */
        fprintf(stderr, "��һ��������δ�յ�Ӧ�𣬱���δ���͡�\n"); /* �����޽�������л���ȷ�ط��� */
        return -1; /* ���÷��������ղ����û��Ժ���ȷ������ */
    }
    message = dbus_message_new_method_call(BLUEZ, link->control, CHARACTERISTIC, "WriteValue"); /* ���Ѻ����������д�롣 */
    if (NULL == message) /* �����Ϣ���䡣 */
        return -1; /* ������׷�Ӳ����� */
    dbus_message_iter_init_append(message, &root); /* �������ֽ����鿪ʼ�� */
    ok = dbus_message_iter_open_container(&root, DBUS_TYPE_ARRAY, "y", &bytes); /* ���������ֽ����顣 */
    ok = ok && dbus_message_iter_append_fixed_array(&bytes, DBUS_TYPE_BYTE, &data, 1); /* ��׷��һ�������ֽڡ� */
    ok = ok && dbus_message_iter_close_container(&root, &bytes); /* ��� ay ������ */
    ok = ok && dbus_message_iter_open_container(&root, DBUS_TYPE_ARRAY, "{sv}", &dict); /* ����д��ѡ� */
    ok = ok && dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry); /* ���� type � */
    ok = ok && dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key); /* д��ѡ������ */
    ok = ok && dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "s", &variant); /* type ���ַ����� */
    ok = ok && dbus_message_iter_append_basic(&variant, DBUS_TYPE_STRING, &type); /* ѡ�� request�� */
    ok = ok && dbus_message_iter_close_container(&entry, &variant); /* ����ѡ��ֵ�� */
    ok = ok && dbus_message_iter_close_container(&dict, &entry); /* �����ֵ�� */
    ok = ok && dbus_message_iter_close_container(&root, &dict); /* ����ѡ�����顣 */
    if (!ok) { /* ��������ʧ�ܲ��ܷ��Ͱ����� */
        dbus_message_unref(message); /* �ͷ���δ���� call ������ */
        return -1; /* ��������ʽ�ظ����͡� */
    }
    ok = dbus_connection_send_with_reply(link->bus, message, &link->pending_control, 10000); /* �첽�Ŷӣ�������ȡ��Ƶ�� */
    dbus_message_unref(message); /* �����Ѿ����з�����������á� */
    if (!ok || NULL == link->pending_control) /* �ڴ治���δ�ܽ�����;���� */
        return -1; /* ����Ĭ�ظ����͡� */
    printf("���� 0x%02x ���ύ���ȴ�д��Ӧ��\n", command); /* ����ʵ���״̬��ȷ���֡� */
    return 0; /* ����ʾ�����ѽ��뷢�Ͷ��С� */
}

int ble_control_result(struct ble_link *link)
{
    DBusMessage *reply = NULL; /* �����Ѿ���ɵ��첽�ظ��� */
    int ret = 0; /* Ĭ��û��ʧ�ܡ� */

    if (NULL == link->pending_control || !dbus_pending_call_get_completed(link->pending_control)) /* δ���ʱ��������ѭ���� */
        return 0; /* ��Ƶ���ռ������С� */
    reply = dbus_pending_call_steal_reply(link->pending_control); /* ȡ�ûظ��Ķ������á� */
    dbus_pending_call_unref(link->pending_control); /* �ͷ���;������Դ�� */
    link->pending_control = NULL; /* �����û�����һ����ȷ���ơ� */
    if (NULL == reply || DBUS_MESSAGE_TYPE_ERROR == dbus_message_get_type(reply)) { /* ��ʱ��Э����󶼲���Ϊ�ɹ��� */
        fprintf(stderr, "����Ӧ��ʧ�ܣ�%s��������ܲ�ȷ�������Զ��ط���\n", NULL == reply ? "no reply" : dbus_message_get_error_name(reply)); /* �����и���������Ľ���߽硣 */
        ret = -1; /* ��ʧ�ܱ�������õ㡣 */
    } else { /* ֻ����ʵ�յ�����Ӧ�����ʾ��Ӧ�� */
        printf("�������յ�д��Ӧ���۾����ձ���͹���״̬��δ֪��\n"); /* ��αװ�豸ҵ����ɡ� */
    }
    if (NULL != reply) /* û�лظ�ʱ���� unref ��ָ�롣 */
        dbus_message_unref(reply); /* �ͷŻظ����á� */
    return ret; /* �������ʧ����ʽֹͣ���ط�¼���� */
}

void ble_close(struct ble_link *link)
{
    if (NULL != link->pending_control) { /* �˳�ʱ��������δȷ���Ŀ��ƽ���� */
        fprintf(stderr, "�˳�ʱ����Ӧ����δ��ɣ����Զ��ط���\n"); /* ��ȷ�����ȷ���� */
        dbus_pending_call_cancel(link->pending_control); /* ȡ�����صȴ�������ŵ�����Ѿ����͵���� */
        dbus_pending_call_unref(link->pending_control); /* �ͷŵȴ���Դ�� */
        link->pending_control = NULL; /* ��ֹ�ظ��ͷš� */
    }
    if (0 <= link->notify_fd) { /* ���ͷ�֪ͨ����Ȩ�� */
        close(link->notify_fd); /* �ر� FD ���� AcquireNotify�� */
        link->notify_fd = -1; /* �����ظ��رա� */
    }
    if (NULL == link->bus) /* ��ʼ��������ȡ������ǰʧ�ܡ� */
        return; /* ����Դ��Ҫ��һ���ͷš� */
    if (dbus_connection_get_is_connected(link->bus)) { /* ֻ�������Կ��òŷ������������� */
        stop_discovery(link); /* �����Լ��Գ��еķ��ֻỰ�� */
        if (link->owns_connection) /* ���Ͽ�������û�н��������ӡ� */
            empty_method(link, link->device, DEVICE, "Disconnect"); /* �����ⷢ�� stop���۾� SD �ɼ���¼���� */
    }
    dbus_connection_close(link->bus); /* ˽�������ɴ�������ʽ�رա� */
    dbus_connection_unref(link->bus); /* �ͷ����ü����� */
    link->bus = NULL; /* ������ͷž���� */
    link->owns_connection = 0; /* ��ǰ�����Ĳ���ӵ���豸���ӡ� */
}
