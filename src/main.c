#include <errno.h> /* ���ֽ�����poll �� recv �Ĵ�����Դ�� */
#include <poll.h> /* �ȴ���Ƶ socket ���ն����롣 */
#include <signal.h> /* Ctrl+C/SIGTERM �������˳���־�� */
#include <stdio.h> /* ����������� */
#include <stdlib.h> /* strtoul �ͽ����˳��롣 */
#include <string.h> /* �򵥲���������ı�ƥ�䡣 */
#include <sys/socket.h> /* ��֪ͨ���ݰ�������Ƶ�� */
#include <unistd.h> /* �ն˶�ȡ�� FD �رա� */
#include "app.h" /* ��ǰ�汾������ */
#include "ble.h" /* BlueZ ͨ�š� */
#include "env_check.h" /* ���� M0 ֻ����顣 */
#include "protocol.h" /* ��ַ�Ϳ���У�顣 */
#include "recording.h" /* �н�������ļ������ߡ� */

static volatile sig_atomic_t stop_requested; /* �����źŴ������������߳�֮�䴫���˳��¼��� */

static void stop_handler(int signal_number)
{
    (void)signal_number; /* �˴��������������˳��ź���Դ�� */
    stop_requested = 1; /* ִֻ���첽�źŰ�ȫ�ı�־��ֵ�� */
}

static void print_usage(const char *program)
{
    printf("�÷���%s --help | --version | --check | --scan | --connect=��ַ\n", program); /* ÿ��ֻѡ��һ�������� */
    printf("  --check [--storage-path=Ŀ¼]   M0 ֻ���������\n"); /* ����֮ǰ�Ĳ������̡� */
    printf("  --scan [--seconds=10]          ��ʱɨ������۾�\n"); /* ɨ��ֻչʾ��ѡ�����Զ����ӡ� */
    printf("  --connect=��ַ [--manual]      ���Ӳ����գ�manual ��ȷ�����ֶ�¼��\n"); /* Ĭ��ֻ���ģ�������¼���� */
    printf("  --record-dir=Recordings        �����ļ������Ŀ¼\n"); /* ��Ŀ¼�����ã���д���û�·���� */
    printf("  --seconds=��                  ����ʱ�ޣ�0 ��ʾ�� Ctrl+C\n"); /* ��ʱֻ�����������ա� */
    printf("  --adapter=hci0                ָ������������\n"); /* �������ʱ���û���ȷѡ�� */
    printf("���Ӻ����� start/stop/auto/standby���س����ͣ�quit ֻ�˳��������ա�\n"); /* �����˳����������۾�ֹͣ�� */
    printf("M1 ����������ʵ�۾���֤ MTU������¼���������ȶ��ԡ�\n"); /* �Զ������Բ��ܴ����������ա� */
}

static int parse_seconds(const char *text, unsigned int *seconds)
{
    char *end = NULL; /* ָ���������δ���ĵ��ַ��� */
    unsigned long value; /* ��ʹ���㹻�����ʱ���͡� */

    if ('0' > text[0] || '9' < text[0]) /* �ܾ����š����ַ����������ı��� */
        return -1; /* ������Чֵ����Ϊ�㡣 */
    errno = 0; /* strtoul �Ĵ�������Ҫ����� errno�� */
    value = strtoul(text, &end, 10); /* ��ʮ���ƽ��������� */
    if (0 != errno || '\0' != *end || 86400 < value) /* ���һ�죬�Ҳ�����β�������� */
        return -1; /* �ܾ��ضϺ������ */
    *seconds = (unsigned int)value; /* ��Χ��֤����ת���� */
    return 0; /* ��ֵ������Ϊʱ�����á� */
}

static int receive_loop(struct ble_link *link, struct recording *recording, unsigned int seconds, int manual)
{
    struct pollfd fds[2] = {{0}}; /* �ֱ�ȴ�֪ͨ�Ϳ�ѡ�Ľ����նˡ� */
    uint8_t packet[AUDIO_PACKET_MAX + 1]; /* ��һ�ֽ�ʶ�𳬳�֪ͨ�� */
    char input[128], command[64] = {0}; /* �����ն����������� */
    size_t used = 0, i; /* ��ǰ�����г��ȺͶ�ȡ�±ꡣ */
    int discard = 0, terminal = isatty(STDIN_FILENO); /* �����ж��������ն˲����ս���ָ� */
    int ret, round, drained, failed = 0; /* poll ����������޶������ʧ��״̬�� */
    ssize_t size; /* recv/read ���з��ŷ���ֵ�� */
    uint8_t value; /* ����У��Ŀ����ֽڡ� */
    int64_t started = recording_clock_ms(0); /* ���ؽ���ʱ�޻�׼�� */
    unsigned long long received = 0; /* ���̶߳�ռ���ռ����������ļ��߳�ֱ�ӹ����� */
    const char *reason = "receiver_exit"; /* ������������Ĭ�ϲ��������۾��Ự֤���� */

    if (manual && 0 > ble_control(link, 0x30)) { /* ֻ����ȷָ�� manual �������ֶ���ʼ�� */
        recording_stop(recording, "control_submit_failed", 1); /* �޷��ύʱ�Ի��պ�̨��Դ�� */
        return -1; /* �ύʧ�ܲ����������ͷ���Դ������ɹ��� */
    }
    printf("���ڵȴ���Ƶ���˳����������Զ�ֹͣ�۾�¼����\n"); /* ���Ѳ������塣 */
    while (!stop_requested) { /* Ctrl+C �� SIGTERM ͨ����־�������ա� */
        if (0 < seconds && (int64_t)seconds * 1000 <= recording_clock_ms(0) - started) { /* ����û�ָ���ı���ʱ�ޡ� */
            reason = "receiver_time_limit"; /* ��¼�ɱ���ʱ��ضϡ� */
            break; /* ���������۾�����ֹͣ�� */
        }
        if (recording_failed(recording)) { /* ��д�߳�֮��ͨ��ͬ���ӿ�ȡ�ù��ϡ� */
            reason = "recording_failed"; /* ��������ԭ�� */
            failed = 1; /* ���ն�Ҳ���뱨��ʧ�ܡ� */
            break; /* ��������ȡ�޷���������ݡ� */
        }
        if (!dbus_connection_read_write_dispatch(link->bus, 0)) { /* �������ƽ����߷��ͺͿ���Ӧ�� */
            reason = "dbus_disconnected"; /* ϵͳ����ʧЧ�������������� */
            failed = 1; /* ��¼�����쳣�� */
            break; /* ����ͳһ��β�� */
        }
        if (0 > ble_control_result(link)) /* ֻ����Ѿ���ɵĿ��ƣ�ʧ�ܲ��Զ��ط��� */
            failed = 1; /* ���ֽ��գ����������ղ��ܰ�ʧ��������ȫ���ɹ��� */
        fds[0].fd = link->notify_fd; /* ��Ƶ֪ͨ����Ȩ�Ѿ��� AcquireNotify ȡ�á� */
        fds[0].events = POLLIN; /* HUP/ERR �� poll �Զ����ء� */
        fds[1].fd = terminal ? STDIN_FILENO : -1; /* ��̨����ʱ����ѯ���롣 */
        fds[1].events = POLLIN; /* �����ն˰����ṩ���ơ� */
        ret = poll(fds, 2, 100); /* �н� I/O �ȴ�����ʱ�����źźͿ���Ӧ�� */
        if (0 > ret) { /* ��ʵϵͳ�������ź��жϷֿ��� */
            if (EINTR == errno) /* �ź�ֻҪ��ص�ѭ���ж��˳��� */
                continue; /* �������������ӹ��ϡ� */
            perror("poll error"); /* ��ͨϵͳ������ errno�� */
            reason = "poll_error"; /* ��ȷԪ�����еĽ���ԭ�� */
            failed = 1; /* ��Ǳ����쳣�� */
            break; /* ���ڹ����п�ת�� */
        }
        if (fds[0].revents & POLLNVAL) { /* ��Ч FD �޷�ͨ����ȡ�ſա� */
            reason = "invalid_notify_fd"; /* ��¼�����������쳣�� */
            failed = 1; /* �����������ص� poll �Ͽ�ת�� */
            break; /* ����ͳһ��Դ������ */
        }
        drained = 0; /* ������δ֤�� socket �Ѷ��ա� */
        if (fds[0].revents & (POLLIN | POLLHUP | POLLERR)) { /* ����ʱҲ�ȶ�ȡ�Ѿ����������֪ͨ�� */
            for (round = 0; round < 64; round++) { /* ���Ƶ��ִ���������������������˳���顣 */
                size = recv(link->notify_fd, packet, sizeof(packet), MSG_DONTWAIT | MSG_TRUNC); /* ����ÿ�� SOCK_SEQPACKET �߽硣 */
                if (0 > size && (EAGAIN == errno || EWOULDBLOCK == errno)) { /* ��ǰ�����Ѷ��ա� */
                    drained = 1; /* HUP �����ڶ��պ����� */
                    break; /* ���������¼������� */
                }
                if (0 > size && EINTR == errno) /* ��ǰ recv ���źŴ�ϡ� */
                    continue; /* ��������δ��ȡ�����ݡ� */
                if (0 >= size || AUDIO_PACKET_MAX < size) { /* ���ߡ���ʵ����򳬳�֪ͨ�����ܰ��Ϸ������档 */
                    reason = 0 == size ? "ble_disconnected" : "notify_read_error"; /* ����ʵ�ʽ��չ��ϡ� */
                    failed = 1; /* ��ǰ����Ƭ�ο��ܱ���ǰ�ضϡ� */
                    goto out; /* ��������е����������߳���β�� */
                }
                if (0 > recording_post(recording, packet, (size_t)size, recording_clock_ms(0), recording_clock_ms(1))) { /* ֻ�������н���С� */
                    reason = "queue_or_writer_failure"; /* �����кͺ�̨ʧ�ܶ���ȷ��ֹ�� */
                    failed = 1; /* ����Ĭ��֡��׷�ϡ� */
                    goto out; /* ��̨�����ѽ��յ���Чǰ׺�� */
                }
                received++; /* ֻͳ���Ѿ��ɹ�Ͷ�ݵ�֪ͨ�� */
                if (0 == received % 50) /* ÿԼһ�����һ�Σ��������ˢ���� */
                    printf("��Ͷ����Ƶ֪ͨ��%llu\n", received); /* �ⲻ��ȫ��·�����Ա�֤�� */
            }
        }
        if (drained && (fds[0].revents & (POLLHUP | POLLERR | POLLNVAL))) { /* ����֪ͨ������ٱ�����·�رա� */
            reason = "ble_disconnected"; /* �������߶Ͽ���ͬ���۾�ֹͣ�� */
            failed = 1; /* ����ǰƬ�����Ӳ�����֤�ݡ� */
            break; /* ��������ƴ����Ƶ�� */
        }
        if (terminal && (fds[1].revents & (POLLIN | POLLHUP))) { /* ֻ��ȡ���ؽ������롣 */
            size = read(STDIN_FILENO, input, sizeof(input)); /* ��ԭ�� read ���� stdio Ԥ������ poll ���¼��� */
            if (0 >= size) { /* EOF ��رս�����ڣ������Կɼ����� */
                terminal = 0; /* ���� EOF �Ϸ������ѡ� */
                continue; /* ��ʱ�޻��źž����˳��� */
            }
            for (i = 0; i < (size_t)size; i++) { /* һ�� read ���ܺ����������С� */
                if ('\n' == input[i]) { /* �س����γ����������ı��� */
                    command[used] = '\0'; /* ���� C �ַ����������� */
                    if (discard) /* �����в��ܽضϳ���Ч��� */
                        fprintf(stderr, "�����й���������δ���͡�\n"); /* ��ȷ�����û����б��ܾ��� */
                    else if (!strcmp(command, "quit")) /* quit ֻ�����������ա� */
                        goto out; /* ����ʽ���� stop�� */
                    else if (0 == protocol_control(command, &value)) /* ��ʶ���ĸ���ȷ������ */
                        ble_control(link, value); /* �첽���󣬺��� poll ����������Ƶ�� */
                    else if (0 < used) /* ���в���ʾ��������� */
                        fprintf(stderr, "������ start��stop��auto��standby �� quit��\n"); /* ��ִ�������ı��� */
                    used = 0; /* ��һ�������ۻ��� */
                    discard = 0; /* ����������״̬�� */
                } else if ('\r' != input[i]) { /* �����ն˵� CRLF�� */
                    if (used + 1 < sizeof(command) && !discard) /* Ϊ NUL Ԥ��һ�ֽڡ� */
                        command[used++] = input[i]; /* ֻ����������Χ���ַ��� */
                    else /* ��������ʱ�ܾ����������С� */
                        discard = 1; /* ���������������� */
                }
            }
        }
    }
out:
    close(link->notify_fd); /* ��ֹͣȡ����֪ͨ�������ļ���βʱ���������ߡ� */
    link->notify_fd = -1; /* ble_close ��Ӧ�ٴιر�ͬһ FD�� */
    if (0 > recording_stop(recording, reason, 1)) /* ���������˳�ԭ�����ſն��У����ⱻ�����ľ�Ĭ��������� */
        failed = 1; /* ��̨ʧ�ܲ����������˳�����ʧ�� */
    return failed ? -1 : 0; /* ����ʾ�������չ����Ƿ������쳣�� */
}

int main(int argc, char **argv)
{
    const char *storage = ".", *root = "Recordings", *adapter = "hci0", *address = NULL; /* �û��ɸ��ǵ�·����������� */
    enum { NONE, HELP, VERSION, CHECK, SCAN, CONNECT } action = NONE; /* ÿ��ִֻ��һ�ֶ�������� */
    int options = 0, manual = 0, i, next, ret = -1; /* ��������λͼ�����ս���� */
    unsigned int seconds = 0; /* ����Ĭ����ʱ�ޣ�ɨ��Ĭ����������Ϊʮ�롣 */
    struct ble_link link = {0}; /* ��ǰ���̶߳�ռ��������Դ�� */
    struct recording *recording = NULL; /* �ļ��̴߳����ɹ���ŷǿա� */
    struct sigaction signal_action = {0}, old_int = {0}, old_term = {0}; /* ���沢�ָ�ԭ�źŴ����� */

    link.notify_fd = -1; /* ʧ��·��Ҳ���ܹر�Ĭ��ֵΪ��ı�׼���롣 */
    for (i = 1; i < argc; i++) { /* ���ּ� argc/argv ����ʽ������ */
        next = NONE; /* ����Ĭ�ϲ����µĶ�������� */
        if (!strcmp(argv[i], "--help")) /* ��ʾ���������� */
            next = HELP; /* �����������������ִ�С� */
        else if (!strcmp(argv[i], "--version")) /* ��ʾ����汾�� */
            next = VERSION; /* ������������ */
        else if (!strcmp(argv[i], "--check")) /* ����ԭ M0 �����ڡ� */
            next = CHECK; /* ��鲻����¼��Ŀ¼�� */
        else if (!strcmp(argv[i], "--scan")) /* ��ʽ������ʱɨ�衣 */
            next = SCAN; /* ���Զ���ѡ�豸�� */
        else if (!strncmp(argv[i], "--connect=", 10)) { /* ��ȷָ��Ҫ���ӵĵ�ַ�� */
            next = CONNECT; /* ������ڲ����ڿ�ʼ¼���� */
            address = argv[i] + 10; /* ���ò����ı�������̬���䡣 */
        } else if (!strncmp(argv[i], "--storage-path=", 15) && !(options & 1) && argv[i][15]) { /* M0 ·��ֻ��������һ���Ҳ���Ϊ�ա� */
            storage = argv[i] + 15; /* ��������Ŀ¼·���� */
            options |= 1; /* ��¼�����ѳ��֡� */
        } else if (!strncmp(argv[i], "--record-dir=", 13) && !(options & 2) && argv[i][13]) { /* ¼����Ŀ¼����Ϊ�ջ��ظ��� */
            root = argv[i] + 13; /* ��̨��ʼ��ʱ�ٽ�����Ŀ¼�� */
            options |= 2; /* ���¼��Ŀ¼������ */
        } else if (!strncmp(argv[i], "--adapter=", 10) && !(options & 4) && argv[i][10]) { /* ������ֻ����ָ��һ�Ρ� */
            adapter = argv[i] + 10; /* ������һ����� hci ��ʽ�� */
            options |= 4; /* ��ǿ����������� */
        } else if (!strncmp(argv[i], "--seconds=", 10) && !(options & 8) && 0 == parse_seconds(argv[i] + 10, &seconds)) { /* �����������������ޡ� */
            options |= 8; /* ����Ĭ�������ʽ�㡣 */
        } else if (!strcmp(argv[i], "--manual") && !manual) { /* ��ʽ��Ȩ���Ӻ󷢳�һ�� start�� */
            manual = 1; /* ����������ʧ�ܺ���ʽ�ط��� */
        } else { /* δ֪����ֵ���ظ�ѡ����ڸ����÷���ǰ�ܾ��� */
            fprintf(stderr, "������Ч���ظ���%s����鿴 --help\n", argv[i]); /* ��ʾ��������λ�á� */
            return 2; /* ���ֲ��������˳��롣 */
        }
        if (NONE != next) { /* �����������㶯���� */
            if (NONE != action) { /* ������ͬʱ��顢ɨ������ӡ� */
                fprintf(stderr, "ÿ��ֻ��ѡ��һ��������\n"); /* ��ȷ��ͻ�� */
                return 2; /* ��ִ���κ��豸������ */
            }
            action = next; /* ����Ψһ������ */
        }
    }
    if (((options & 1) && CHECK != action) || ((options & 2 || manual) && CONNECT != action) ||
        ((options & 12) && SCAN != action && CONNECT != action) ||
        (CONNECT == action && !protocol_address_valid(address))) { /* ���ѡ���붯������ϡ� */
        fprintf(stderr, "ѡ���������ƥ�䣬�����ӵ�ַ��ʽ����\n"); /* �����ʴ����豸·���� */
        return 2; /* �������󱣳��޸����á� */
    }
    if (NONE == action || HELP == action) { /* �޲���Ĭ�ϸ��������� */
        print_usage(argv[0]); /* ���Զ������κ�ҵ�� */
        return 0; /* �����ɹ��� */
    }
    if (VERSION == action) { /* �汾��ѯ������ BlueZ�� */
        printf("%s %s\n", APP_NAME, APP_VERSION); /* ����ɺ˶Ե������汾�� */
        return 0; /* ��ѯ�ɹ��� */
    }
    if (CHECK == action) /* ֻ����������Բ���ʼ�� BLE�� */
        return 0 > env_check(storage) ? 1 : 0; /* ���� M0 ��ʧ�����塣 */
    if (SCAN == action && !(options & 8)) /* ɨ��δָ��ʱ�ޡ� */
        seconds = 10; /* ʹ����ȷ��ʮ��Ĭ��ֵ�� */
    if (SCAN == action && 0 == seconds) /* ���������޷���ռ����Դ�� */
        return 2; /* �û�Ӧ��������ɨ��ʱ���� */
    signal_action.sa_handler = stop_handler; /* �źŴ�������ֻ���� sig_atomic_t�� */
    sigemptyset(&signal_action.sa_mask); /* ���������������źš� */
    if (0 > sigaction(SIGINT, &signal_action, &old_int)) /* ����ԭ Ctrl+C ��Ϊ�� */
        return 1; /* ��ʼ��ʧ�ܲ��������ӡ� */
    if (0 > sigaction(SIGTERM, &signal_action, &old_term)) { /* ͬʱ֧���ܿ���ֹ�� */
        sigaction(SIGINT, &old_int, NULL); /* �����Ѿ����ĵĴ��������� */
        return 1; /* ����������ʼ��ʱ�˳��� */
    }
    if (0 > ble_open(&link, adapter)) /* �Ⱥ˶�ϵͳ������������� */
        goto out; /* �������ʼ�����ӡ� */
    if (SCAN == action) { /* ɨ�費�����洢�̺߳�Ŀ¼�� */
        ret = ble_scan(&link, seconds, &stop_requested); /* ִ����ʱ���֡� */
        goto out; /* չʾ����������� */
    }
    if (0 > recording_start(&recording, root)) { /* ����׼����֮ǰ�ͽ����н���С� */
        fprintf(stderr, "¼����̨��ʼ��ʧ�ܣ���鿴��ǰ��Ŀ¼���ڴ�� pthread ����\n"); /* �����̷߳���������ͳ� errno�� */
        goto out; /* ����û��������ʱ���ġ� */
    }
    if (0 > ble_connect(&link, address, &stop_requested)) /* ָ���豸��Э�鶼ͨ����Ż�ȡ��֪ͨ FD�� */
        goto out; /* ��̨��δ�յ�������������Ƭ�Ρ� */
    ret = receive_loop(&link, recording, seconds, manual); /* ���߳�ֻ������պͿ��ơ� */
    recording = NULL; /* receive_loop ���ſա�join ���ͷź�̨״̬�� */
out:
    if (0 <= link.notify_fd) { /* ��ʼ��ʧ�ܿ����Ѿ�ȡ��֪ͨ��Դ�� */
        close(link.notify_fd); /* ��ֹͣ����֪ͨ�� */
        link.notify_fd = -1; /* ��ֹ˫�عرա� */
    }
    if (NULL != recording) /* ����ѭ��δ����ʱҲҪ���պ�̨�� */
        recording_stop(recording, "connection_setup_failed", 1); /* ���������������ļ��� */
    ble_close(&link); /* �����Լ��ķ��֡����ӡ����������ƺ����ߡ� */
    sigaction(SIGTERM, &old_term, NULL); /* �ָ����뱾����ǰ�Ĵ�����ʽ�� */
    sigaction(SIGINT, &old_int, NULL); /* ���ճ����ź����á� */
    return 0 > ret ? 1 : 0; /* ���ڲ�ʧ��ת���ɱ�׼�����˳��롣 */
}
