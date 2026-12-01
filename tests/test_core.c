#include <assert.h> /* ����ʧ���������ط���״̬�� */
#include <dirent.h> /* ���ʵ�����ɵ����ں�Ƭ��Ŀ¼�� */
#include <fcntl.h> /* ֻ����� WAV �ļ��� */
#include <stdint.h> /* ��ȷ WAV С���ֶΡ� */
#include <stdio.h> /* ������Խ���� */
#include <string.h> /* ����ļ�����Ԫ���ݡ� */
#include <sys/stat.h> /* �ж�����ļ���С�� */
#include <unistd.h> /* read/close�� */
#include <opus/opus.h> /* ʹ�ÿ�����˹��ϳ���������ʹ���û�¼���� */
#include "protocol.h" /* ���ⴿЭ�麯���� */
#include "recording.h" /* ������ʵ��̨¼�����̡� */

static uint32_t u32(const uint8_t *data)
{
    return (uint32_t)data[0] | ((uint32_t)data[1] << 8) | ((uint32_t)data[2] << 16) | ((uint32_t)data[3] << 24); /* ������ȡ WAV С��ֵ�� */
}

static void inspect_recordings(const char *root)
{
    DIR *days = opendir(root), *clips = NULL; /* ���Һ�̨ʵ�ʽ������ļ��С� */
    struct dirent *day = NULL, *clip = NULL; /* Ŀ¼��ֻ����һ�� readdir ǰʹ�á� */
    char date_path[4096], path[4096], json[1024] = {0}; /* ��֪����·���㹻�̡� */
    uint8_t header[44]; /* ֻ��������ʵ WAV ͷ�� */
    struct stat st = {0}; /* ��֤�ļ������� RIFF ���ݳ���һ�¡� */
    unsigned int files = 0, frames = 0; /* ������ʵ�������ֻ�������롣 */
    int fd, length; /* �ļ������·����ʽ�����ȡ� */
    ssize_t size; /* Ԫ���ݶ�ȡ�ֽ����� */

    assert(NULL != days); /* ����Ŀ¼Ӧ�ɺ�̨������ */
    while (NULL != (day = readdir(days))) { /* ��������Ŀ¼�� */
        if ('.' == day->d_name[0]) /* ����ϵͳĿ¼� */
            continue; /* �����븸Ŀ¼�� */
        length = snprintf(date_path, sizeof(date_path), "%s/%s", root, day->d_name); /* ƴ�ӱ���������Ŀ¼�� */
        assert(0 < length && sizeof(date_path) > (size_t)length); /* ��ֹ�����Լ��ض�·���� */
        clips = opendir(date_path); /* ��ȡ�����Ƭ���б��� */
        assert(NULL != clips); /* ��Ŀ¼��ֻӦ��������Ŀ¼�� */
        while (NULL != (clip = readdir(clips))) { /* ���ÿ����������Ƭ�Ρ� */
            if ('.' == clip->d_name[0]) /* ���� . �� ..�� */
                continue; /* ���뿪����Ŀ¼�� */
            length = snprintf(path, sizeof(path), "%s/%s/audio.wav", date_path, clip->d_name); /* ��ʽ�ļ�Ӧ�ѷ����� */
            assert(0 < length && sizeof(path) > (size_t)length); /* ���·�������� */
            fd = open(path, O_RDONLY); /* ��ȡʵ��������ݡ� */
            assert(0 <= fd); /* ȱ�� WAV �����㱣��ɹ��� */
            assert(sizeof(header) == read(fd, header, sizeof(header))); /* ��׼ͷ���������� */
            assert(0 == fstat(fd, &st)); /* ���ʵ���ļ���С�� */
            assert(!memcmp(header, "RIFF", 4) && !memcmp(header + 8, "WAVE", 4)); /* ��֤������ʶ�� */
            assert(16000 == u32(header + 24) && 1 == header[22] && 16 == header[34]); /* ��֤�����ʡ���������λ� */
            assert(st.st_size == (off_t)u32(header + 40) + 44); /* ���ܷ�������α������ WAV�� */
            assert(0 == u32(header + 40) % (AUDIO_SAMPLES * 2)); /* ���ݳ��ȱ��������� 20ms ֡�� */
            frames += u32(header + 40) / (AUDIO_SAMPLES * 2); /* ���������ѷ���֡���� */
            assert(0 == close(fd)); /* ����ͬ�������������� */
            length = snprintf(path, sizeof(path), "%s/%s/metadata.json", date_path, clip->d_name); /* ��ȡ��Ӧ��������Ϣ�� */
            assert(0 < length && sizeof(path) > (size_t)length); /* ���·�������� */
            fd = open(path, O_RDONLY); /* ���޸�Ԫ���ݡ� */
            assert(0 <= fd); /* ÿ�� WAV Ӧ��״̬��¼�� */
            size = read(fd, json, sizeof(json) - 1); /* Ϊ�ַ���������Ԥ���ռ䡣 */
            assert(0 < size); /* �����ܿ�Ԫ���ݡ� */
            json[size] = '\0'; /* ���ڼ���ܿ� JSON �ֶΡ� */
            assert(NULL != strstr(json, "\"status\": \"ready\"")); /* ��ʽ�ļ���״̬����ƥ�䡣 */
            assert(NULL != strstr(json, "\"incomplete\": true")); /* �쳣�߽粻�ܱ���ĬĨ���� */
            assert(0 == close(fd)); /* �ͷ�Ԫ���ݾ���� */
            files++; /* �ۼ���ɵĶ���Ƭ�Ρ� */
        }
        assert(0 == closedir(clips)); /* �ͷ�Ƭ��Ŀ¼���� */
    }
    assert(0 == closedir(days)); /* �ͷ�����Ŀ¼���� */
    assert(3 == files && 5 == frames); /* ȱ��/�ظ�/����/������ֻ��������������°��� */
}

int main(int argc, char **argv)
{
    OpusEncoder *encoder = NULL; /* ��Ϊ�������ɹ̶���������Ƶ�� */
    struct recording *recording = NULL; /* ʹ����ʵ�̺߳���ʵ�ļ�ʵ�֡� */
    opus_int16 pcm[AUDIO_SAMPLES] = {0}; /* �˹������������û������� */
    uint8_t packet[AUDIO_PACKET_MAX] = {0}, command; /* ����֪ͨ����֤����ӳ�䡣 */
    uint16_t sequence, order[] = {65534, 65535, 0, 2, 2, 1, 3}; /* �������ơ�ȱ�ڡ��ظ��;ɰ��� */
    unsigned int missing; /* ȱ�������Ķ������ԡ� */
    int error, size; /* ��������͸��س��ȡ� */
    size_t i; /* �����԰��±ꡣ */
    int64_t mono = recording_clock_ms(0), real = recording_clock_ms(1); /* ��ǰ���Ե�����ʱ�ӡ� */

    assert(2 == argc); /* ��ʱ�����Ŀ¼�� shell ��װ�ṩ�� */
    assert(protocol_address_valid("02:00:00:00:00:01")); /* ʹ����ȷ�ı��ع������Ե�ַ�� */
    assert(!protocol_address_valid("../not-an-address")); /* ·���ı����ܳ�Ϊ�豸������ */
    assert(0 == protocol_control("start", &command) && 0x30 == command); /* ��֤��ʵ�����ֽڡ� */
    assert(0 > protocol_control("compat", &command)); /* ����δ֪������� 0x33�� */
    assert(SEQUENCE_NEXT == protocol_sequence(65535, 0, &missing)); /* ��֤���Ż��ơ� */
    assert(SEQUENCE_GAP == protocol_sequence(0, 2, &missing) && 1 == missing); /* ��֤ȱ�������� */
    assert(SEQUENCE_DUPLICATE == protocol_sequence(2, 2, &missing)); /* �ظ��������ٴα��档 */
    assert(SEQUENCE_OLD == protocol_sequence(2, 1, &missing)); /* �ɰ����ܵ���ƴ�ӡ� */
    encoder = opus_encoder_create(AUDIO_RATE, 1, OPUS_APPLICATION_VOIP, &error); /* �����ϳ���Ƶ�������� */
    assert(NULL != encoder && OPUS_OK == error); /* �����ʼ���� */
    assert(OPUS_OK == opus_encoder_ctl(encoder, OPUS_SET_BITRATE(32000))); /* �������۾�Ŀ��һ�¡� */
    size = opus_encode(encoder, pcm, AUDIO_SAMPLES, packet + 3, AUDIO_PACKET_MAX - 3); /* �����Ϸ� 20ms ���ء� */
    assert(0 < size); /* �ϳɱ���ʧ�ܲ��ܼ������Խ��ա� */
    assert(0 == protocol_audio(packet, (size_t)size + 3, &sequence)); /* ��֤֪ͨ�ṹ�ɱ����ܡ� */
    packet[2] = 1; /* ���첻֧�ֵķ�Ƭ�š� */
    assert(0 > protocol_audio(packet, (size_t)size + 3, &sequence)); /* ��������ܷ�Ƭ�� */
    packet[2] = 0; /* �ָ��Ϸ�֪ͨ�ṹ�� */
    assert(0 == recording_start(&recording, argv[1])); /* ������ʵ�ļ��������̡߳� */
    assert(0 > recording_post(recording, packet, AUDIO_PACKET_MAX + 1, mono, real)); /* �ܾ����������Ҳ�Խ�縴�ơ� */
    for (i = 0; i < sizeof(order) / sizeof(order[0]); i++) { /* ˳��Ͷ���쳣���С� */
        packet[0] = (uint8_t)order[i]; /* ���ŵ��ֽڡ� */
        packet[1] = (uint8_t)(order[i] >> 8); /* ���Ÿ��ֽڡ� */
        if (6 == i) /* �����һ���°�ǰ���뻵���� */
            assert(0 == recording_post(recording, packet, 3, mono + (int64_t)i * 20, real)); /* ������Э�������߾ܾ����Ǳ߽硣 */
        assert(0 == recording_post(recording, packet, (size_t)size + 3, mono + (int64_t)i * 20, real)); /* Ͷ��֪ͨ������ */
    }
    assert(0 == recording_stop(recording, "test_end", 1)); /* �ſ�֮���ټ���ļ��� */
    inspect_recordings(argv[1]); /* ��֤����������Ŀ¼��WAV ��Ԫ���ݡ� */
    opus_encoder_destroy(encoder); /* �ͷźϳ���Ƶ�������� */
    printf("PASS: protocol, WAV sample counts and discontinuity segmentation\n"); /* ������Ϊ��֤����� */
    return 0; /* ���ж��Զ�ͨ���� */
}
