#include <assert.h> /* ���ڸ�����Է�����ʹ�ö��ԡ� */
#include <fcntl.h> /* �������Ծ����ļ��� */
#include <signal.h> /* shell ��������������ֹ���Է��� */
#include <stdint.h> /* ����֪ͨ�ֽڡ� */
#include <stdio.h> /* �����ļ����ܿز�����ϡ� */
#include <stdlib.h> /* �����˳��롣 */
#include <string.h> /* ģ�ⷽ����·��ƥ�䡣 */
#include <sys/socket.h> /* ͨ����ʵ Unix FD ���� AcquireNotify�� */
#include <unistd.h> /* ���Խ��̵� FD �������ڡ� */
#include <dbus/dbus.h> /* ʹ����ʵ D-Bus ������� FD ���ݡ� */
#include <opus/opus.h> /* ���ɺϳ���Ƶ�����漰�û�¼���� */
#include "protocol.h" /* ֻ��������Э���ʶ����Ӧ�ɲ��Զ������졣 */

#define BASE "/org/bluez/hci0" /* ���������е������������ */
#define DEV BASE "/dev_02_00_00_00_00_01" /* ��ȷ�ı��ع������Ե�ַ�� */
#define SVC DEV "/service0001" /* ���Է������·���� */
#define AUDIO SVC "/char0001" /* ������Ƶ����·���� */
#define CODEC SVC "/char0002" /* ���Ա�������·���� */
#define CONTROL SVC "/char0003" /* ���Կ�������·���� */

static void add_property(DBusMessageIter *props, const char *name, int type, const char *signature, const void *value)
{
    DBusMessageIter entry, variant; /* �����׼ sv �ֵ�� */

    assert(dbus_message_iter_open_container(props, DBUS_TYPE_DICT_ENTRY, NULL, &entry)); /* �����ԡ� */
    assert(dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &name)); /* д���������� */
    assert(dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, signature, &variant)); /* ����ʵ���ͷ�װֵ�� */
    assert(dbus_message_iter_append_basic(&variant, type, value)); /* д��һ����������ֵ�� */
    assert(dbus_message_iter_close_container(&entry, &variant)); /* ��� variant�� */
    assert(dbus_message_iter_close_container(props, &entry)); /* ����ֵ�� */
}

static DBusMessage *managed(DBusMessage *request, const char *mode, int connected)
{
    DBusMessage *reply = dbus_message_new_method_return(request); /* ������ʵ�����ظ��� */
    DBusMessageIter root, objects, object, interfaces, iface, props; /* ���� ObjectManager ǩ���㼶�� */
    const char *paths[] = {BASE, DEV, SVC, AUDIO, CODEC, CONTROL}; /* ������������ */
    const char *types[] = {"org.bluez.Adapter1", "org.bluez.Device1", "org.bluez.GattService1",
                           "org.bluez.GattCharacteristic1", "org.bluez.GattCharacteristic1", "org.bluez.GattCharacteristic1"}; /* ÿ������Ľӿڡ� */
    const char *uuids[] = {GLASS_AUDIO, GLASS_CODEC, GLASS_CONTROL}; /* ������ʵ���� UUID�� */
    const char *text; /* ��ǰҪ���ӵ��ַ����� */
    dbus_bool_t yes = TRUE, is_connected = connected; /* ����ֵ����ʹ�� D-Bus ���͡� */
    int i; /* �����±ꡣ */

    assert(NULL != reply); /* ���Ա������ܺ��Է���ʧ�ܡ� */
    if (!strcmp(mode, "malformed")) { /* ��֤�ͻ��˾ܾ������ ObjectManager ���͡� */
        text = "not-an-object-dictionary"; /* �����ṩ�����ݲ��֡� */
        assert(dbus_message_append_args(reply, DBUS_TYPE_STRING, &text, DBUS_TYPE_INVALID)); /* ���ʹ���ǩ���� */
        return reply; /* �ͻ���Ӧ��ʽʧ�ܶ����Ǳ����� */
    }
    dbus_message_iter_init_append(reply, &root); /* �ӵ�һ���ظ�������ʼ�� */
    assert(dbus_message_iter_open_container(&root, DBUS_TYPE_ARRAY, "{oa{sa{sv}}}", &objects)); /* �������ֵ䡣 */
    for (i = 0; i < 6; i++) { /* ������������ա� */
        assert(dbus_message_iter_open_container(&objects, DBUS_TYPE_DICT_ENTRY, NULL, &object)); /* �򿪶��� */
        assert(dbus_message_iter_append_basic(&object, DBUS_TYPE_OBJECT_PATH, &paths[i])); /* ָ������·���� */
        assert(dbus_message_iter_open_container(&object, DBUS_TYPE_ARRAY, "{sa{sv}}", &interfaces)); /* �ӿ��ֵ䡣 */
        assert(dbus_message_iter_open_container(&interfaces, DBUS_TYPE_DICT_ENTRY, NULL, &iface)); /* �򿪵�ǰ�ӿڡ� */
        assert(dbus_message_iter_append_basic(&iface, DBUS_TYPE_STRING, &types[i])); /* д��ӿ����� */
        assert(dbus_message_iter_open_container(&iface, DBUS_TYPE_ARRAY, "{sv}", &props)); /* �������ֵ䡣 */
        if (0 == i) { /* ������������ʵ�������ԡ� */
            add_property(&props, "Powered", DBUS_TYPE_BOOLEAN, "b", &yes); /* ��ʾģ��������ѿ����� */
        } else if (1 == i) { /* �豸��������ɨ��;�ȷ��ַ��λ�� */
            text = "02:00:00:00:00:01"; /* ���ع����ĺϳɵ�ַ�� */
            add_property(&props, "Address", DBUS_TYPE_STRING, "s", &text); /* ������ַƥ�䡣 */
            text = "OMI Glass"; /* ģ�⵱ǰ�̼��㲥���� */
            add_property(&props, "Name", DBUS_TYPE_STRING, "s", &text); /* ����ɨ��չʾ��ѡ�� */
            text = BASE; /* �豸���ڵ�ǰ����������� */
            add_property(&props, "Adapter", DBUS_TYPE_OBJECT_PATH, "o", &text); /* ��������������ݡ� */
            add_property(&props, "Connected", DBUS_TYPE_BOOLEAN, "b", &is_connected); /* ��ӳ���ӵ���״̬�� */
        } else if (2 == i) { /* ��ȷ��������� */
            text = GLASS_SERVICE; /* ���ݷ��� UUID�� */
            add_property(&props, "UUID", DBUS_TYPE_STRING, "s", &text); /* �ͻ��˾ݴ˶�λ���� */
            text = DEV; /* ��������ڲ����豸�� */
            add_property(&props, "Device", DBUS_TYPE_OBJECT_PATH, "o", &text); /* ��ֹ���豸��ƥ�䡣 */
        } else { /* Ϊ�����������ø��� UUID �ͷ�������� */
            text = uuids[i - 3]; /* ���̶�˳��ѡ���������͡� */
            add_property(&props, "UUID", DBUS_TYPE_STRING, "s", &text); /* д������� UUID�� */
            text = SVC; /* ����������ָ������ */
            add_property(&props, "Service", DBUS_TYPE_OBJECT_PATH, "o", &text); /* �ͻ��˱���˶Ը����ԡ� */
        }
        assert(dbus_message_iter_close_container(&iface, &props)); /* ����������顣 */
        assert(dbus_message_iter_close_container(&interfaces, &iface)); /* ��ɽӿ�� */
        assert(dbus_message_iter_close_container(&object, &interfaces)); /* ��ɽӿ����顣 */
        assert(dbus_message_iter_close_container(&objects, &object)); /* ��ɶ���� */
    }
    assert(dbus_message_iter_close_container(&root, &objects)); /* ������������ֵ䡣 */
    return reply; /* �ɷ�����ѭ��ͳһ���ͺ��ͷš� */
}

static void send_audio(int fd, unsigned int count, int corrupt)
{
    OpusEncoder *encoder = NULL; /* ֻ���ɲ��Ծ����� */
    opus_int16 pcm[AUDIO_SAMPLES] = {0}; /* �˹��������������������� */
    uint8_t packet[AUDIO_PACKET_MAX] = {0}; /* ��ͷ�ͱ��븺�ء� */
    int error, size; /* �����ʼ����ʵ�ʸ��س��ȡ� */
    unsigned int i; /* Ҫ���͵�֡�±ꡣ */
    uint16_t sequence; /* �ӻ��Ƹ�����ʼ�����Կͻ��˴����� */

    encoder = opus_encoder_create(AUDIO_RATE, 1, OPUS_APPLICATION_VOIP, &error); /* ʹ�ù�������ӿںϳɸ��ء� */
    assert(NULL != encoder && OPUS_OK == error); /* ������������Ч�� */
    size = opus_encode(encoder, pcm, AUDIO_SAMPLES, packet + 3, AUDIO_PACKET_MAX - 3); /* ���ɺϷ� 20ms ���� */
    assert(0 < size); /* ����ʧ�ܲ��ܵ�����ʧ�ܡ� */
    if (corrupt) { /* �����ʱ����ȷ���ڲ� CBR ���ȷǷ��ĸ��ء� */
        packet[3] = 0x01; /* ���� 10ms ������֡����ʱ����Ϊ 20ms�� */
        packet[4] = 0; /* ��֡ CBR ��ʣ�೤��Ϊ�������������ܾ��� */
        size = 2; /* �����𻵸���������֤��������� */
    }
    for (i = 0; i < count; i++) { /* �����ɳ����ͻ��˵��� 64 ���Ķ��߻�ѹ�� */
        sequence = (uint16_t)(65530U + i); /* ���� 65535 �� 0 �Ļ��ơ� */
        packet[0] = (uint8_t)sequence; /* ���ŵ��ֽڡ� */
        packet[1] = (uint8_t)(sequence >> 8); /* ���Ÿ��ֽڡ� */
        assert(size + 3 == send(fd, packet, (size_t)size + 3, MSG_NOSIGNAL)); /* ÿ�� seqpacket ��Ӧһ��֪ͨ�� */
    }
    opus_encoder_destroy(encoder); /* �ͷźϳɱ������� */
}

int main(int argc, char **argv)
{
    DBusError error; /* ����Ự���ߵĴ������ */
    DBusConnection *bus = NULL; /* ���Է��񲻷���ϵͳ�������ߡ� */
    DBusMessage *request = NULL, *reply = NULL; /* ÿ������ͻظ��� */
    DBusMessageIter root, value, bytes, options, entry, variant; /* �����͹��췽�������� */
    const char *mode, *interface, *name, *key, *type; /* �ܿز���ģʽ�ͷ����ֶΡ� */
    dbus_bool_t boolean = TRUE; /* Powered/ServicesResolved ��ģ��ֵ�� */
    dbus_uint16_t mtu; /* ͨ������ FD ���ݷ��ص� MTU�� */
    unsigned char codec, *command = NULL; /* �������ͺ�д���ֽڡ� */
    int connected = 0, sockets[2] = {-1, -1}, notify = -1, count, file; /* ����״̬����Դ����� */

    assert(3 == argc); /* shell �ṩ ready �ļ������ģʽ�� */
    mode = argv[2]; /* ��ʹ��δ��֤���ⲿ�������á� */
    dbus_error_init(&error); /* ��ʼ�����ߴ���ṹ�� */
    bus = dbus_bus_get_private(DBUS_BUS_SESSION, &error); /* ������ dbus-run-session ��������ʱ���ߡ� */
    assert(NULL != bus); /* �������߱����������� */
    assert(DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER == dbus_bus_request_name(bus, "org.bluez", DBUS_NAME_FLAG_DO_NOT_QUEUE, &error)); /* ��ռ��ʱ�������� */
    file = open(argv[1], O_WRONLY | O_CREAT | O_EXCL, 0600); /* ֪ͨ shell ��������ȡ�á� */
    assert(0 <= file); /* �����Ǽ����û��ļ��� */
    assert(0 == close(file)); /* �����ļ����豣���򿪾���� */
    for (;;) { /* ģ�����ֻ�ڸò����ӽ��������С� */
        assert(dbus_connection_read_write(bus, 100)); /* ͨ����ʵ���ߵȴ������� */
        request = dbus_connection_pop_message(bus); /* ȡ�õ�ǰ��������Ϣ�� */
        if (NULL == request) /* ��ʱ��������Ϣ�� */
            continue; /* �����������ڵ����� */
        if (DBUS_MESSAGE_TYPE_METHOD_CALL != dbus_message_get_type(request)) { /* ���������Լ�������֪ͨ�� */
            dbus_message_unref(request); /* �ͷŷǷ�����Ϣ�� */
            continue; /* �ȴ���һ���á� */
        }
        reply = dbus_message_new_method_return(request); /* Ĭ�Ϸ����ɹ��ջظ��� */
        assert(NULL != reply); /* ��������Ϣ���䡣 */
        if (dbus_message_is_method_call(request, "org.freedesktop.DBus.ObjectManager", "GetManagedObjects")) { /* ���ر�׼����ͼ�� */
            dbus_message_unref(reply); /* ʹ��ר�Ź�����ֵ�ظ��� */
            reply = managed(request, mode, connected); /* ÿ�η�ӳ��ǰ����״̬�� */
        } else if (dbus_message_is_method_call(request, "org.freedesktop.DBus.Properties", "Get")) { /* ���ؿͻ��˱���Ĳ������ԡ� */
            assert(dbus_message_get_args(request, &error, DBUS_TYPE_STRING, &interface, DBUS_TYPE_STRING, &name, DBUS_TYPE_INVALID)); /* �˶� ss ������ */
            boolean = !strcmp(name, "Connected") ? connected : TRUE; /* δ����ʱ����αװ�����ӡ� */
            dbus_message_iter_init_append(reply, &root); /* Get ���ص��� variant�� */
            assert(dbus_message_iter_open_container(&root, DBUS_TYPE_VARIANT, "b", &value)); /* ��������Ϊ������ */
            assert(dbus_message_iter_append_basic(&value, DBUS_TYPE_BOOLEAN, &boolean)); /* д������ֵ�� */
            assert(dbus_message_iter_close_container(&root, &value)); /* ��� variant�� */
        } else if (dbus_message_is_method_call(request, "org.bluez.Device1", "Connect")) { /* �ͻ�����ʽ�������ӡ� */
            connected = 1; /* �������Զ�ȡ�����ѽ���״̬�� */
        } else if (dbus_message_is_method_call(request, "org.bluez.Device1", "Disconnect")) { /* �ͻ��������Լ������ӡ� */
            connected = 0; /* ����ģ�����ӡ� */
        } else if (dbus_message_is_method_call(request, "org.bluez.GattCharacteristic1", "ReadValue")) { /* ����������ȡ�� */
            codec = !strcmp(mode, "bad_codec") ? 20 : 21; /* ����ģʽ���ܱ��ͻ����ƹ��� */
            command = &codec; /* fixed_array ��Ҫ���ֽ�ָ���ַ�� */
            dbus_message_iter_init_append(reply, &root); /* ay ΪΨһ���ز����� */
            assert(dbus_message_iter_open_container(&root, DBUS_TYPE_ARRAY, "y", &bytes)); /* �������顣 */
            assert(dbus_message_iter_append_fixed_array(&bytes, DBUS_TYPE_BYTE, &command, 1)); /* ֻ����һ�������ֽڡ� */
            assert(dbus_message_iter_close_container(&root, &bytes)); /* ��ɱ������顣 */
        } else if (dbus_message_is_method_call(request, "org.bluez.GattCharacteristic1", "AcquireNotify")) { /* ʹ������ Unix FD ���Խ���·�ߡ� */
            if (!strcmp(mode, "no_acquire")) { /* ��ǰ������ⲻ�ṩ AcquireNotify�� */
                dbus_message_unref(reply); /* �ĳɱ�׼����ظ��� */
                reply = dbus_message_new_error(request, "org.bluez.Error.NotSupported", "test unsupported"); /* �ͻ��˱�����ȷʧ�ܡ� */
            } else { /* ������С MTU ģʽ��������ʵ socket�� */
                assert(0 == socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sockets)); /* ����֪ͨ�߽硣 */
                mtu = !strcmp(mode, "low_mtu") ? 23 : 247; /* ������ʵֵ�жϣ����ǹ̶� 517�� */
                assert(dbus_message_append_args(reply, DBUS_TYPE_UNIX_FD, &sockets[0], DBUS_TYPE_UINT16, &mtu, DBUS_TYPE_INVALID)); /* ��Ϣ���� FD �ĸ����� */
                assert(0 == close(sockets[0])); /* ���Է����ͷŴ����ԭʼ���á� */
                notify = sockets[1]; /* ��������������ˡ� */
            }
        } else if (dbus_message_is_method_call(request, "org.bluez.GattCharacteristic1", "WriteValue")) { /* ��֤��ʵ������������� */
            if (!strcmp(mode, "control_error")) { /* ģ�������ѷ������豸�ܾ����ơ� */
                dbus_message_unref(reply); /* ����ʵ����ظ��滻�ճɹ��ظ��� */
                reply = dbus_message_new_error(request, "org.bluez.Error.Failed", "test command rejected"); /* �ͻ��˱�����ʾ������ʧ�ܡ� */
                goto send_reply; /* ��������Ƶ����͵͵��ʧ�ܱ�ɳɹ��� */
            }
            assert(dbus_message_has_signature(request, "aya{sv}")); /* ����ʹ���ֽ������ѡ���ֵ䡣 */
            assert(dbus_message_iter_init(request, &root)); /* �����������顣 */
            dbus_message_iter_recurse(&root, &bytes); /* ȡ��ʵ�������ֽڡ� */
            dbus_message_iter_get_fixed_array(&bytes, &command, &count); /* ����ֽ������� */
            assert(1 == count && 0x30 == command[0]); /* ������ֻ������ȷ�� manual start�� */
            dbus_message_iter_next(&root); /* ����д��ѡ���ֵ䡣 */
            dbus_message_iter_recurse(&root, &options); /* ��ȡΨһ type �ֵ�� */
            dbus_message_iter_recurse(&options, &entry); /* ������������ֵ�� */
            dbus_message_iter_get_basic(&entry, &key); /* ��ȡѡ����� */
            assert(!strcmp(key, "type")); /* д��ģʽ����ȱʧ�� */
            dbus_message_iter_next(&entry); /* �Ƶ� variant�� */
            dbus_message_iter_recurse(&entry, &variant); /* ȡ���ַ���ֵ�� */
            dbus_message_iter_get_basic(&variant, &type); /* ��ȡ�������͡� */
            assert(!strcmp(type, "request")); /* ������������Ӧ��� */
            assert(0 <= notify); /* ����������ȡ��֪ͨ������ */
            send_audio(notify, !strcmp(mode, "drop") ? 130 : 3, !strcmp(mode, "bad_opus")); /* ͬʱ�������������Ͷ��߻�ѹ�� */
            if (!strcmp(mode, "drop")) { /* ģ�ⷢ�������������ߡ� */
                close(notify); /* �ÿͻ���ͬʱ�����ɶ��� HUP�� */
                notify = -1; /* ��������ʱ�ظ��رա� */
            }
        } else { /* ���ַ���ֻ��ȷ�Ͽͻ��˴����˱�׼�ӿڡ� */
            assert(dbus_message_is_method_call(request, "org.bluez.Adapter1", "SetDiscoveryFilter") ||
                   dbus_message_is_method_call(request, "org.bluez.Adapter1", "StartDiscovery") ||
                   dbus_message_is_method_call(request, "org.bluez.Adapter1", "StopDiscovery")); /* δԤ�ڷ���Ӧʹ����ʧ�ܡ� */
        }
send_reply:
        assert(dbus_connection_send(bus, reply, NULL)); /* ���ظ����͸���ʵ�ͻ��ˡ� */
        dbus_connection_flush(bus); /* ���Է���֤�����ظ���ʱ��� */
        dbus_message_unref(reply); /* ���յ�ǰ�ظ��� */
        dbus_message_unref(request); /* ���յ�ǰ���� */
    }
}
