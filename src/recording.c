#include <errno.h> /* �ļ������ EINTR�� */
#include <fcntl.h> /* open/pwrite �ı�־�� */
#include <limits.h> /* PATH_MAX ����·�������� */
#include <pthread.h> /* �н���еĻ��⡢����������д���̡߳� */
#include <stdint.h> /* WAV �ֶκ�ʱ������͡� */
#include <stdio.h> /* ���������ʽ��Ԫ���ݡ� */
#include <stdlib.h> /* ������ͷŵ���¼�������ġ� */
#include <string.h> /* �ַ�����������ݸ��ơ� */
#include <sys/stat.h> /* mkdir/stat ���Ŀ¼�� */
#include <time.h> /* ����ʱ���뱾�����ڡ� */
#include <unistd.h> /* �ļ���д�͹رա� */
#include <opus/opus.h> /* ��ÿ������ Opus ����Ϊ PCM16�� */
#include "protocol.h" /* ֪ͨ��ʽ��֡������ */
#include "recording.h" /* ģ�鹫���ӿڡ� */

#define RECORD_QUEUE 512 /* ���Լ 10.24 ��֪ͨ����ʱֹͣ����ȷ������ */
#define SILENCE_MS 2000 /* �ް�������ƶϴ���߽磬������һ�仰������ */

struct received_packet {
    uint8_t data[AUDIO_PACKET_MAX]; /* ����֪ͨ���������������ջ�����ָ�롣 */
    size_t size; /* ������ʵ���ֽ����� */
    int64_t mono_ms; /* ���յ���ʱ�䣬���ڱ߽��жϡ� */
    int64_t real_ms; /* ��������ʱ�䣬����Ŀ¼������ */
};

struct recording {
    pthread_t thread; /* ��ռ¼���ļ����̡߳� */
    pthread_mutex_t mutex; /* ֻ�������к��̼߳�״̬�����������ļ� I/O�� */
    pthread_cond_t cond; /* �°����˳���ʱ����д���̡߳� */
    struct received_packet queue[RECORD_QUEUE]; /* �̶���������ֹ�޽������� */
    size_t head, count; /* ���ж��±�����а����� */
    int stopping, failed; /* �� mutex ��������ֹ�͹���״̬�� */
    char final_reason[48]; /* ���̴߳�����ڲ�����ԭ�򣬲������û��ı��� */
    int final_incomplete; /* �����쳣����Ҫ��ǲ������� */
    char root[PATH_MAX]; /* �û�ѡ���¼����Ŀ¼�� */
    char clip[PATH_MAX]; /* ��ǰ����Ƭ��Ŀ¼�� */
    int raw_fd, wav_fd; /* ��д���߳�ʹ�ã�-1 ��ʾδ�򿪡� */
    OpusDecoder *decoder; /* ÿ������Ƭ��ʹ�ö����Ľ���״̬�� */
    uint32_t frames; /* �ѳɹ�д��� 20ms ��Ƶ֡���� */
    uint16_t previous, first, last; /* ȫ���Ӱ��ź͵�ǰƬ�ΰ��ŷ�Χ�� */
    int have_previous, incomplete, next_incomplete; /* ���������ֶξ�ʾ�� */
    int64_t started_ms, last_mono, checkpoint_ms; /* ��ǰƬ�ν���ʱ������̽��ġ� */
};

int64_t recording_clock_ms(int realtime)
{
    struct timespec ts = {0}; /* ����ϵͳʱ�ӷ���ֵ�� */

    if (0 > clock_gettime(realtime ? CLOCK_REALTIME : CLOCK_MONOTONIC, &ts)) /* ����;ѡ��ʱ�ӡ� */
        return -1; /* �����߲��ܰ�ʧ�ܵ�����Чʱ���㡣 */
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000; /* ����ת��Ϊ���롣 */
}

static int write_all(int fd, const void *data, size_t size)
{
    const uint8_t *bytes = data; /* �ӵ�ǰ��δд�����ֽڼ����� */
    ssize_t count; /* write ���ܷ��ض�д�� EINTR�� */

    while (0 < size) { /* ֱ��ȫ��д����������ʵ�������� */
        count = write(fd, bytes, size); /* �ļ� I/O ֻ��д���߳�ִ�С� */
        if (0 > count && EINTR == errno) /* �źŴ��ʱ�ɼ���ͬһʣ�����ݡ� */
            continue; /* ���� EINTR ���ɳɹ���ȱʧ�� */
        if (0 >= count) { /* ���չͬ�����ܵ�����ɡ� */
            if (0 == count) /* Ϊ�޽�չ����ṩ��ȷ����ԭ�� */
                errno = EIO; /* ��ʾ�ײ�д��δ�ƽ��� */
            return -1; /* ����δ����ļ������������� WAV�� */
        }
        bytes += count; /* ֻ����������д�����ֽڡ� */
        size -= (size_t)count; /* ����ʣ�೤�ȡ� */
    }
    return 0; /* �����ֽ��Ѿ�д���� */
}

static int make_directories(const char *path)
{
    char buf[PATH_MAX] = {0}; /* �����𼶹���Ŀ¼�� */
    struct stat st = {0}; /* �ж��Ѿ����ڵ�·���Ƿ�ΪĿ¼�� */
    size_t i, len; /* �ַ�λ�ú͸�Ŀ¼���ȡ� */
    char saved; /* ��ʱ����·���ָ��ַ��� */

    len = strlen(path); /* ����֤�����ٸ��ơ� */
    if (0 == len || sizeof(buf) <= len) { /* ��������·����ضϡ� */
        errno = ENAMETOOLONG; /* ���ϲ㱨��·����Ч�� */
        return -1; /* ���Դ���·������д�롣 */
    }
    memcpy(buf, path, len + 1); /* ��ͬ NUL ��������֤��·���� */
    for (i = 1; i <= len; i++) { /* �ӵڶ����ַ���ʼ����������·����б�ܡ� */
        if ('/' != buf[i] && '\0' != buf[i]) /* ��������Ŀ¼�߽������ */
            continue; /* �����ַ�����Ҫ����Ŀ¼�� */
        saved = buf[i]; /* ����ָ����Ա�ָ�����·���� */
        buf[i] = '\0'; /* ��ʱ�õ�һ����Ŀ¼�� */
        if (0 > mkdir(buf, 0700)) { /* ¼��Ŀ¼Ĭ�Ͻ���ǰ�û��ɷ��ʡ� */
            if (EEXIST != errno || 0 > stat(buf, &st) || !S_ISDIR(st.st_mode)) /* �Ѵ����ļ����ܵ���Ŀ¼�� */
                return -1; /* �����󲻼���������Ŀ¼�� */
        }
        buf[i] = saved; /* �ָ��ָ����ٴ�����һ�㡣 */
    }
    return 0; /* ��Ŀ¼����Ҫ��Ŀ¼�����á� */
}

static void put_u32(uint8_t *data, uint32_t value)
{
    unsigned int i; /* WAV �ֶι̶�Ϊ�ĸ�С���ֽڡ� */

    for (i = 0; i < 4; i++) /* ������ CPU �����Ĵ�С�˻�ṹ����롣 */
        data[i] = (uint8_t)(value >> (8 * i)); /* �ӵ�λ����λд���� */
}

static int wav_header(struct recording *r)
{
    uint8_t header[44] = {0}; /* ��׼ PCM WAV �� 44 �ֽ�ͷ�� */
    uint32_t bytes = r->frames * AUDIO_SAMPLES * 2U; /* ������ PCM16 ÿ���������ֽڡ� */
    size_t done = 0; /* pwrite ��д���ͷ���ֽ����� */
    ssize_t ret; /* ͷ������ͬ�����ܱ��źŴ�ϻ��д�� */

    memcpy(header, "RIFF", 4); /* RIFF �ļ���ʶ�� */
    put_u32(header + 4, bytes + 36); /* RIFF ��С��������ǰ���ֽڡ� */
    memcpy(header + 8, "WAVEfmt ", 8); /* WAV ������ fmt �ӿ顣 */
    put_u32(header + 16, 16); /* PCM fmt �ӿ鳤�ȡ� */
    header[20] = 1; /* ��Ƶ����Ϊ PCM�� */
    header[22] = 1; /* ֻ��һ�������� */
    put_u32(header + 24, AUDIO_RATE); /* ÿ��������� */
    put_u32(header + 28, AUDIO_RATE * 2U); /* ÿ���ֽ����� */
    header[32] = 2; /* ��֡�Ŀ����Ϊ�����ֽڡ� */
    header[34] = 16; /* ÿ���� 16 λ�� */
    memcpy(header + 36, "data", 4); /* PCM �����ӿ顣 */
    put_u32(header + 40, bytes); /* ʵ�� PCM ���ݳ��ȡ� */
    while (done < sizeof(header)) { /* ��֤ͷ��ȫ�����¡� */
        ret = pwrite(r->wav_fd, header + done, sizeof(header) - done, (off_t)done); /* ���ı�����д��ƫ�ơ� */
        if (0 > ret && EINTR == errno) /* ���Ա���ϵ�ϵͳ�������ԡ� */
            continue; /* ��ԭƫ�Ƽ����� */
        if (0 >= ret) /* ʧ�ܻ�û�н�չ����Ϊ�ļ�δ��ɡ� */
            return -1; /* �������ļ�����Ϊ ready�� */
        done += (size_t)ret; /* ֻ�ۼ�������ɵ��ֽڡ� */
    }
    return 0; /* ��ǰ������д��ͷ���� */
}

static int metadata(struct recording *r, const char *status, const char *reason)
{
    char path[PATH_MAX], target[PATH_MAX], text[1024]; /* �̶�����·�����ܿ��ֶε� JSON�� */
    int fd = -1, length, ret = -1; /* ������ȡ����Դ��ʧ��״̬�� */

    if ((int)sizeof(path) <= snprintf(path, sizeof(path), "%s/metadata.json.tmp", r->clip)) /* ������·���ضϡ� */
        return -1; /* ��ǰƬ�β������Ԫ����д�롣 */
    if ((int)sizeof(target) <= snprintf(target, sizeof(target), "%s/metadata.json", r->clip)) /* ���ɷ���·���� */
        return -1; /* ����������Ŀ¼�� */
    length = snprintf(text, sizeof(text), "{\n  \"schema\": 1,\n  \"status\": \"%s\",\n  \"reason\": \"%s\",\n  \"started_ms\": %lld,\n  \"sample_rate\": 16000,\n  \"channels\": 1,\n  \"sample_width\": 2,\n  \"frames\": %u,\n  \"duration_ms\": %llu,\n  \"first_sequence\": %u,\n  \"last_sequence\": %u,\n  \"incomplete\": %s,\n  \"integrity\": \"received_packets_only\"\n}\n",
                      status, reason, (long long)r->started_ms, r->frames,
                      (unsigned long long)r->frames * 20, r->first, r->last, r->incomplete ? "true" : "false"); /* ֻд�ڲ�ö���ַ������������û�·�����豸��ַ�� */
    if (0 > length || sizeof(text) <= (size_t)length) /* ����ʽ�����û�б��ضϡ� */
        return -1; /* ������������ JSON�� */
    fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600); /* Ԫ������ʱ�ļ����Ե�ǰ�û����š� */
    if (0 > fd) /* �ļ��޷�����ʱ��������״̬�� */
        return -1; /* �����к��� rename�� */
    if (0 > write_all(fd, text, (size_t)length) || 0 > fsync(fd)) /* ����д����Ҫ��ͬ���� */
        goto out; /* ʧ��ʱ�ر��Ѿ��򿪵��ļ��� */
    if (0 > close(fd)) { /* �ر�ʧ�ܲ�����Ϊ��ɡ� */
        fd = -1; /* close �����ظ��ر�ͬһ�������� */
        return -1; /* ������ʱ�ļ�����ϡ� */
    }
    fd = -1; /* ��ȷ��Դ�Ѿ��ͷš� */
    if (0 > rename(path, target)) /* ͬĿ¼ԭ���滻Ԫ���ݡ� */
        goto out; /* ԭ����ЧԪ�����Ա����� */
    ret = 0; /* ��Ǳ���Ԫ���ݲ�����ɡ� */
out:
    if (0 <= fd) /* ֻ��ʵ��ȡ�õ�����������Ҫ�ͷš� */
        close(fd); /* ����·���ͷ���ʱ�ļ������ */
    return ret; /* �ϲ�����Ƿ�ֹͣ��ǰ¼���� */
}

static int seal_clip(struct recording *r, const char *reason, int incomplete)
{
    char source[PATH_MAX], target[PATH_MAX]; /* WAV ��ʱ·������ʽ·���� */
    int ret = 0; /* ���ܵ�ǰƬ����β����� */

    if (0 > r->raw_fd) /* û�п�ʼ��Ƭ�β��������ļ��� */
        return 0; /* ���Լ����ȴ��װ����˳��� */
    r->incomplete |= incomplete; /* �κβ�����֤�ݶ����뱣���� */
    if (0 > wav_header(r) || 0 > fsync(r->raw_fd) || 0 > fsync(r->wav_fd)) /* ��Ҫ�����ݺ�ͷ��ͬ���� */
        ret = -1; /* ͬ��ʧ��ʱ���������� WAV�� */
    if (0 > close(r->raw_fd)) /* ԭʼ���ݾ���ɴ��̸߳���رա� */
        ret = -1; /* ������д/�ر��쳣�� */
    if (0 > close(r->wav_fd)) /* PCM �ļ�ͬ������ɹ��رա� */
        ret = -1; /* ʧ��ʱ���� pending �ļ��� */
    r->raw_fd = r->wav_fd = -1; /* �رպ����������Ч�����ǡ� */
    opus_decoder_destroy(r->decoder); /* Ƭ�ν����ͷ������״̬�� */
    r->decoder = NULL; /* ��ֹ�˳�ʱ�����ͷš� */
    if ((int)sizeof(source) <= snprintf(source, sizeof(source), "%s/audio.wav.pending", r->clip) ||
        (int)sizeof(target) <= snprintf(target, sizeof(target), "%s/audio.wav", r->clip)) /* �������Ŀ��·���� */
        ret = -1; /* ·������ʱ��ִ�� rename�� */
    if (0 == ret && 0 > rename(source, target)) /* ��ɺ�ŷ���Ϊ��ʽ WAV�� */
        ret = -1; /* ����Դ�ļ���������� */
    if (0 > metadata(r, 0 == ret ? "ready" : "error", reason)) /* ��󷢲�����״̬�� */
        ret = -1; /* Ԫ����ʧ��Ҳ����������ɡ� */
    printf("¼��Ƭ�Σ�%s��֡��=%u������=%s��������=%d\n", r->clip, r->frames, reason, r->incomplete); /* ���� SSH ���ԡ� */
    return ret; /* ���̴������̴߳��ݸ����նˡ� */
}

static int open_clip(struct recording *r, const struct received_packet *packet, uint16_t sequence)
{
    struct tm local = {0}; /* �����һ������ʱ�̵ı������ڡ� */
    time_t seconds = (time_t)(packet->real_ms / 1000); /* ����ת��Ϊ�����롣 */
    char date[16], stamp[32], parent[PATH_MAX], path[PATH_MAX]; /* �̶��������ں��ļ�·���� */
    int index, error, length, result = -1; /* Ĭ��ϵͳ����Opus ��ʼ�����󵥶����֡� */

    if (NULL == localtime_r(&seconds, &local)) /* ������Чʱ����ͳ���ʵ���ڡ� */
        return -1; /* ֹͣ����Ƭ�δ����� */
    if (0 == strftime(date, sizeof(date), "%Y-%m-%d", &local) ||
        0 == strftime(stamp, sizeof(stamp), "%Y%m%d_%H%M%S", &local)) /* �������ں��뼶ǰ׺�� */
        return -1; /* �����޷���ʽ��ʱ��ȷʧ�ܡ� */
    length = snprintf(parent, sizeof(parent), "%s/%s", r->root, date); /* ���ɰ���鵵Ŀ¼�� */
    if (0 > length || sizeof(parent) <= (size_t)length || 0 > make_directories(parent)) /* ������·���ضϻ�Ŀ¼ʧ�ܡ� */
        return -1; /* ������̨���ϴ����� */
    for (index = 1; index <= 99999; index++) { /* ͬ��Ŀ¼�ö�����ű��⸲�ǡ� */
        length = snprintf(r->clip, sizeof(r->clip), "%s/%s_%05d", parent, stamp, index); /* Ƭ�������ɱ���ʱ��ͱ����ɡ� */
        if (0 > length || sizeof(r->clip) <= (size_t)length) /* ���Ŀ¼�������� */
            return -1; /* ��ʹ�ýض�Ŀ¼�� */
        if (0 == mkdir(r->clip, 0700)) /* ԭ�Ӵ�����ռƬ��Ŀ¼�� */
            break; /* ��Ŀ¼���԰�ȫд���ļ��� */
        if (EEXIST != errno) /* ֻ���Ѵ���ʱ�ų�����һ����š� */
            return -1; /* ��ʵ�洢���ϲ��ܿ������ڸǡ� */
    }
    if (99999 < index) /* ����Ѿ��ľ��� */
        return -1; /* �����Ǿ�¼���� */
    r->frames = 0; /* ��Ƭ�������������㿪ʼ�� */
    r->first = r->last = sequence; /* ��¼��ǰƬ�ε���ʼ���š� */
    r->started_ms = packet->real_ms; /* ���õ�һ����������ʱ�䡣 */
    r->incomplete = r->next_incomplete; /* ������һ���߽��쳣�ľ�ʾ�� */
    r->next_incomplete = 0; /* ��ʾֻת������ǰ��Ƭ�Ρ� */
    r->checkpoint_ms = packet->mono_ms; /* ��ʼһ�����̼����ʱ�� */
    r->decoder = opus_decoder_create(AUDIO_RATE, 1, &error); /* ÿ�ζ��������������������� */
    if (NULL == r->decoder || OPUS_OK != error) { /* �������ʹ�� errno ����� */
        fprintf(stderr, "opus_decoder_create: %s\n", opus_strerror(error)); /* ֱ������ⷵ�صĴ��� */
        result = -2; /* ʹ���ڲ���ǣ������ϲ����� perror�� */
        goto fail; /* �����Ѵ�����Ƭ����Դ�� */
    }
    length = snprintf(path, sizeof(path), "%s/audio.packets", r->clip); /* ����ԭʼ��·����ȡ�����賤�ȡ� */
    if (0 > length || sizeof(path) <= (size_t)length) /* ��ʹ�ñ��ضϵ��ļ����� */
        goto fail; /* ��ֹ�򿪱��ضϵ�·���� */
    r->raw_fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600); /* ԭʼ����ֹ���ǡ� */
    if (0 > r->raw_fd) /* ����ʧ��ʱ����װ����¼���� */
        goto fail; /* �ͷŽ������� */
    length = snprintf(path, sizeof(path), "%s/audio.wav.pending", r->clip); /* ��ʽ���ǰʹ�� pending ��׺�� */
    if (0 > length || sizeof(path) <= (size_t)length) /* ��ļ���ҲҪ������顣 */
        goto fail; /* ���Խض�·������д�롣 */
    r->wav_fd = open(path, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600); /* ��дȨ������ pwrite ���� WAV ͷ�� */
    if (0 > r->wav_fd || 0 > wav_header(r) || 44 != lseek(r->wav_fd, 44, SEEK_SET)) /* Ԥ�� WAV ͷ�����ݴ�ƫ�� 44 ��ʼ�� */
        goto fail; /* �������ʼ���ļ������� */
    if (0 > metadata(r, "receiving", "first_packet")) /* �����¼�Ѵ���Ƭ�Ρ� */
        goto fail; /* Ԫ����ʧ��Ҳ��Ҫֹͣ�� */
    return 0; /* ��ǰƬ���Ѿ�׼����д�롣 */
fail:
    if (0 <= r->raw_fd) /* ԭʼ�ļ������Ѿ������� */
        close(r->raw_fd); /* �ͷ�ʵ��ȡ�õ���Դ�� */
    if (0 <= r->wav_fd) /* WAV ����Ҳ�Ѵ����� */
        close(r->wav_fd); /* ���� pending �ļ�����αװ��ɡ� */
    r->raw_fd = r->wav_fd = -1; /* ��ֹ�����ظ��رա� */
    if (NULL != r->decoder) /* ���ͷųɹ�ȡ�õĿ���� */
        opus_decoder_destroy(r->decoder); /* ʧ��ʱ���ս�����Դ�� */
    r->decoder = NULL; /* �������ָ�롣 */
    return result; /* ��ϵͳ�Ϳ������ཻ���̴߳����� */
}

static int process_packet(struct recording *r, const struct received_packet *packet)
{
    uint16_t sequence; /* ��ǰ����֪ͨ�еİ��š� */
    unsigned int missing = 0; /* ��ǰȱ�ڵ�ʵ�ʰ����� */
    enum sequence_result step; /* �������жϽ���� */
    opus_int16 pcm[AUDIO_SAMPLES]; /* �̶���С�� 20ms ���뻺������ */
    uint8_t bytes[AUDIO_SAMPLES * 2]; /* ��ʽ����С�� PCM16 ���ݡ� */
    char line[512]; /* ����ԭʼ��ʱ�����ʮ�����Ƹ����� */
    int length, samples, ret; /* �ı����ȡ��������ͷֲ���󷵻�ֵ�� */
    size_t i; /* ���ֽ�/����ת���±ꡣ */

    if (0 > protocol_audio(packet->data, packet->size, &sequence)) { /* �ȼ��֪ͨ�ṹ��ʱ���� */
        fprintf(stderr, "���������ڴ˴��ֶβ��ܾ���֪ͨ\n"); /* �������������α������Ƶ�� */
        r->next_incomplete = 1; /* ��һ��ЧƬ�α����߽��쳣��ʾ�� */
        return seal_clip(r, "invalid_packet", 1); /* ��ǰ����ǰ׺���Զ������档 */
    }
    if (0 <= r->raw_fd && SILENCE_MS <= packet->mono_ms - r->last_mono) /* �����еĽ���ʱ��Ҳ����߽��顣 */
        if (0 > seal_clip(r, "receive_gap", 0)) /* ���羲Ĭ���Ǿ�ȷ�����߽硣 */
            return -1; /* �ļ���βʧ����Ҫֹͣ�� */
    if (r->have_previous) { /* �װ�û��ǰ����ɱȽϡ� */
        step = protocol_sequence(r->previous, sequence, &missing); /* �������ơ�ȱ���͵��� */
        if (SEQUENCE_NEXT != step) { /* �κΰ����쳣������߽�ƴ�ӡ� */
            fprintf(stderr, "�����쳣��ȱ��=%u������=%d\n", missing, step); /* ��¼�ɹ۲���쳣�� */
            r->next_incomplete = 1; /* ������ǰ׺Ҳ���б߽羯ʾ�� */
            if (0 > seal_clip(r, "sequence_error", 1)) /* ����ɴ�ǰ�յ����������ݡ� */
                return -1; /* �洢�������Ϸ��ء� */
            if (SEQUENCE_GAP != step) /* �ظ���ɰ�û���µ���Ч��Ƶ�� */
                return 0; /* ������ǰ����ţ��ȴ��µ�ǰ������ */
        }
    }
    if (0 <= r->raw_fd && UINT32_MAX / (AUDIO_SAMPLES * 2U) - 1U <= r->frames) /* �� RIFF �������ǰ��Ƭ�� */
        if (0 > seal_clip(r, "riff_limit", 0)) /* �����ļ�Ҳ���ܽض��������ȡ� */
            return -1; /* ��Ƭʧ��ʱֹͣ�� */
    if (0 > r->raw_fd) { /* ��һ���Ŵ���������Ƭ��Ŀ¼�� */
        ret = open_clip(r, packet, sequence); /* ������ʼ������ķ��ࡣ */
        if (0 > ret) /* ��ʼ��ʧ�ܲ���ʹ�ð��Ʒ�ļ��� */
            return ret; /* �� Opus ������ϵͳ����ֱ𴫵ݡ� */
    }
    length = snprintf(line, sizeof(line), "%lld %lld ", (long long)packet->real_ms, (long long)packet->mono_ms); /* �������ֽ���ʱ�ӡ� */
    for (i = 0; i < packet->size; i++) /* ��ǰЭ����� 163 �ֽڣ������������Ѹ��ǡ� */
        length += snprintf(line + length, sizeof(line) - (size_t)length, "%02x", packet->data[i]); /* ԭ����������֪ͨ�� */
    line[length++] = '\n'; /* ÿ��֪ͨʹ�õ���һ�С� */
    if (0 > write_all(r->raw_fd, line, (size_t)length)) /* ԭʼ����������ת������д�롣 */
        return -1; /* ����ʧ��ʱ����δ����ļ��� */
    samples = opus_decode(r->decoder, packet->data + 3, (opus_int32)(packet->size - 3), pcm, AUDIO_SAMPLES, 0); /* ֻ�����յ��İ��������ò�֡�� */
    if (AUDIO_SAMPLES != samples) { /* ����𻵺ͳ��ȱ仯�����ܷ���Ϊ���� WAV�� */
        fprintf(stderr, "Opus ����ʧ�ܻ�������������%s\n", 0 > samples ? opus_strerror(samples) : "sample count"); /* ʹ�� Opus �Լ��Ĵ���ӿڡ� */
        return -2; /* ԭʼ���� pending �ļ��������Ҳ����� errno�� */
    }
    for (i = 0; i < AUDIO_SAMPLES; i++) { /* WAV �̶�ʹ��С�� PCM16�� */
        bytes[i * 2] = (uint8_t)(uint16_t)pcm[i]; /* д��Ͱ�λ�� */
        bytes[i * 2 + 1] = (uint8_t)((uint16_t)pcm[i] >> 8); /* д��߰�λ�� */
    }
    if (0 > write_all(r->wav_fd, bytes, sizeof(bytes))) /* ȫ֡д���������֡���� */
        return -1; /* ��д�����ܵ�������֡�� */
    r->frames++; /* �ۼ��ѳɹ�д���֡���� */
    r->last = r->previous = sequence; /* ���µ�ǰƬ�������ӵ�ˮλ�� */
    r->have_previous = 1; /* ����֪ͨ���Խ��а����顣 */
    r->last_mono = packet->mono_ms; /* ʹ�ý���ʱ�䣬��ʹ��д�̺�ʱ�жϱ߽硣 */
    if (1000 <= packet->mono_ms - r->checkpoint_ms) { /* һ�����ֻ��ͬ��Ŀ�ꡣ */
        if (0 > wav_header(r) || 0 > fsync(r->raw_fd) || 0 > fsync(r->wav_fd) || 0 > metadata(r, "receiving", "checkpoint")) /* ͬ������֤��ǰ׺�� */
            return -1; /* ʧ�����������������������ֻ��һ�롣 */
        r->checkpoint_ms = packet->mono_ms; /* �ɹ����ƽ����㡣 */
    }
    return 0; /* ��ǰ����֡����ɹ��� */
}

static void *writer_thread(void *arg)
{
    struct recording *r = arg; /* �̶߳�ռ�ļ��ͽ���״̬�� */
    struct received_packet packet; /* ���Ӻ�������е�ǰ֪ͨ������ */
    struct timespec deadline = {0}; /* ��������ʹ�õ�������ʱ�䡣 */
    int ret, stopping, have_packet, local_failed; /* ͬ������ͱ���״̬���ա� */

    for (;;) { /* ���������н���У�ֱ���رղ��ſա� */
        ret = pthread_mutex_lock(&r->mutex); /* �������к��˳���־�� */
        if (ret) { /* pthread ����ʹ�÷����룬��ʹ�� errno�� */
            fprintf(stderr, "pthread_mutex_lock: %s\n", strerror(ret)); /* ����ͬ�����ϡ� */
            return r; /* �ǿ��߳̽���� join �ܹ�ʶ��ʧ�ܡ� */
        }
        while (0 == r->count && !r->stopping) { /* �����������Ѻ�������¼�������� */
            if (0 > clock_gettime(CLOCK_MONOTONIC, &deadline)) { /* ��ȡ�����ȴ���׼��������� */
                perror("clock_gettime error"); /* �����þ�ʱ������޽���ٳ�ʱ�� */
                r->failed = r->stopping = 1; /* �����ڷ���ʧ�ܡ� */
                break; /* �ͷ��������ʧ�������� */
            }
            deadline.tv_nsec += 100000000; /* ��ȴ� 100ms���Ա����հ���Ĭ�� */
            if (1000000000 <= deadline.tv_nsec) { /* ���������λ�� */
                deadline.tv_sec++; /* ����һ�롣 */
                deadline.tv_nsec -= 1000000000; /* ���벿�ֱ�����Ч��Χ�� */
            }
            ret = pthread_cond_timedwait(&r->cond, &r->mutex, &deadline); /* �ȴ������ݻ�߽���ʱ�̡� */
            if (ETIMEDOUT == ret) /* ��ʱ�����ڲ�����״̬����ļ��߽硣 */
                break; /* �뿪�ȴ�ѭ���� */
            if (ret) { /* ��ʵͬ���������ɹ۲��ʧ��״̬�� */
                fprintf(stderr, "pthread_cond_timedwait: %s\n", strerror(ret)); /* ʹ�÷�����˵��ԭ�� */
                r->failed = r->stopping = 1; /* ���г����ڼ䷢�����ϡ� */
                break; /* �˳��ȴ��� */
            }
        }
        have_packet = 0 < r->count; /* ������ȡ�ö���״̬���ա� */
        stopping = r->stopping; /* ������ȡ����ֹ״̬�� */
        local_failed = r->failed; /* ������Ͽ��գ���������ֱ�Ӷ�ȡ������־�� */
        if (have_packet) { /* ������������ʱ�����ſա� */
            packet = r->queue[r->head]; /* ���Ƶ�ǰ����֪ͨ�� */
            r->head = (r->head + 1) % RECORD_QUEUE; /* �����ƽ����±ꡣ */
            r->count--; /* ���ٹ������м����� */
        }
        pthread_mutex_unlock(&r->mutex); /* �ļ�����ǰ�����ͷŶ������� */
        if (local_failed) /* �ȴ���ʱ��ʧ�ܲ��ܷ���������β�ļ��� */
            goto fail; /* ��������״̬�� pending ���ݡ� */
        if (have_packet) { /* ��ǰֻ�����Լ��Ѿ����Ƴ��İ��� */
            ret = process_packet(r, &packet); /* ���շֲ�����ļ��Ϳ�����Լ��Ĵ�����Դ�� */
            if (-1 == ret) /* ��ͨϵͳ����ʧ�ܲ��� errno�� */
                perror("recording file I/O error"); /* ������� ENOSPC��Ȩ�޻�ͬ������ */
            if (0 > ret) /* ʵ�ʴ��̻�������ֹͣ��̨�� */
                goto fail; /* ��Ǵ��󲢱���ԭʼ�ļ��� */
        } else if (stopping) { /* �ر������Ҷ����ſպ������β�� */
            if (0 > seal_clip(r, r->final_reason, r->final_incomplete)) /* ����ԭ���ɹرշ����������á� */
                goto fail; /* ��β�����ܱ���ɹ��� */
            return NULL; /* �ļ������߳������˳��� */
        } else if (0 <= r->raw_fd && SILENCE_MS <= recording_clock_ms(0) - r->last_mono) { /* ֻ�ڶ��п�ʱ�ƶϾ�Ĭ�߽硣 */
            if (0 > seal_clip(r, "receive_silence", 0)) /* ͬ�����رյ�ǰ�յ���ǰ׺�� */
                goto fail; /* ���̴�����Ҫֹͣ���ա� */
        }
    }
fail:
    fprintf(stderr, "¼����̨�����ļ���������δ������ݱ���Ϊ pending��\n"); /* ���� errno ð�� Opus ���� */
    if (0 <= r->raw_fd) { /* ��δ�������ļ�ֻ�رգ��������ɳɹ� WAV�� */
        r->incomplete = 1; /* ʧ�����ݲ��ñ�����Ϊ������ */
        metadata(r, "error", "storage_or_decode_error"); /* ������������Ԫ���ݣ����̹��Ͽ���ʹ�˲�Ҳʧ�ܡ� */
        close(r->raw_fd); /* �ͷ�ԭʼ���ݾ���� */
        if (0 <= r->wav_fd) /* WAV �����Ѿ���ɲ���д�롣 */
            close(r->wav_fd); /* ���� pending ���ݹ������ָ��� */
        r->raw_fd = r->wav_fd = -1; /* ��ֹ�ⲿ�����ظ��رա� */
    }
    if (NULL != r->decoder) /* ������Ҳ�����ͷš� */
        opus_decoder_destroy(r->decoder); /* ʧ��ʱ���տ�״̬�� */
    r->decoder = NULL; /* ������ͷŶ��� */
    pthread_mutex_lock(&r->mutex); /* ��������״̬��Ҫͬ���� */
    r->failed = 1; /* ������ѭ��������ʧ�ܲ��˳��� */
    pthread_mutex_unlock(&r->mutex); /* ������������ѭ���� */
    return NULL; /* �ȴ����߳� join ���ա� */
}

int recording_start(struct recording **result, const char *root)
{
    struct recording *r = NULL; /* ʧ��ǰ��������߱�¶���ʼ��״̬�� */
    pthread_condattr_t attr; /* Ϊ��������ѡ�񵥵�ʱ�ӡ� */
    int ret; /* pthread ���صĴ����롣 */

    *result = NULL; /* ȷ��ʧ��ʱ������û����Чָ�롣 */
    if (PATH_MAX - 96 <= strlen(root)) { /* Ϊ���ڡ�Ƭ�α�ź��ļ��������ռ䡣 */
        errno = ENAMETOOLONG; /* ����ʧ��ԭ�� */
        perror("recording root path error"); /* ϵͳ���ʹ����ڷ���������� */
        return -1; /* ���ض��û�Ŀ¼�� */
    }
    if (0 > make_directories(root)) { /* ��ʱֻ������Ŀ¼��Ƭ�εȴ���һ���� */
        perror("create recording root error"); /* Ŀ¼����ʹ����ʵ errno�� */
        return -1; /* Ŀ¼������ʱ����ʼ���ա� */
    }
    r = calloc(1, sizeof(*r)); /* һ�η���̶��������к�״̬�� */
    if (NULL == r) { /* ���������� */
        perror("calloc recording error"); /* ����ʧ��ʹ��ϵͳ������Դ�� */
        return -1; /* ������û�ж��е��̡߳� */
    }
    strcpy(r->root, root); /* �����Ѿ���ǰ����֤�� */
    r->raw_fd = r->wav_fd = -1; /* -1 ��ʾ��δ��Ƭ���ļ��� */
    ret = pthread_mutex_init(&r->mutex, NULL); /* ��ʼ�����ٽ����������� */
    if (ret) /* ���ԭ���߳̽ӿڷ���ֵ�� */
        goto err_alloc; /* ֻ�ͷ��ѷ���״̬�� */
    ret = pthread_condattr_init(&attr); /* ��ʼ�������������ԡ� */
    if (ret) /* ����ʧ��ʱ���ܼ����� */
        goto err_mutex; /* �����ѳ�ʼ���������� */
    ret = pthread_condattr_setclock(&attr, CLOCK_MONOTONIC); /* �߽��жϲ���УʱӰ�졣 */
    if (0 == ret) /* ֻ��������Ч�Ŵ������������� */
        ret = pthread_cond_init(&r->cond, &attr); /* ʹ�õ���ʱ�ӵĵȴ������� */
    pthread_condattr_destroy(&attr); /* ���Զ������ۺ����Ƿ�ɹ��������١� */
    if (ret) /* ����ʧ�ܽ�����ȡ����Դ��Ӧ������·���� */
        goto err_mutex; /* ������δ�ɹ���ʼ�������������� */
    ret = pthread_create(&r->thread, NULL, writer_thread, r); /* ����Ψһ�ļ������ߡ� */
    if (ret) /* ���߳�ʱ�������ƽ�����׼���� */
        goto err_cond; /* �������������� */
    *result = r; /* ������Դ���ú��ٽ��������ġ� */
    return 0; /* ��̨���ն����Ѿ����� */
err_cond:
    pthread_cond_destroy(&r->cond); /* �����Ѵ������������� */
err_mutex:
    pthread_mutex_destroy(&r->mutex); /* �����Ѵ����������� */
err_alloc:
    fprintf(stderr, "recording pthread init: %s\n", strerror(ret)); /* pthread �������� ret�� */
    free(r); /* ���չ̶�����״̬�� */
    return -1; /* �������߼�����ʧ�ܡ� */
}

int recording_post(struct recording *r, const uint8_t *data, size_t size, int64_t mono_ms, int64_t real_ms)
{
    struct received_packet *packet; /* ָ������׼�����Ķ��в�λ�� */
    int ret; /* ԭ��ͬ���ӿڵķ����롣 */

    if (AUDIO_PACKET_MAX < size || 0 > mono_ms || 0 > real_ms) /* �����Ƴ���������Чʱ������롣 */
        return -1; /* �ɽ��շ���ȷֹͣ�����档 */
    ret = pthread_mutex_lock(&r->mutex); /* �����ٽ�����ִ�д��̲����� */
    if (ret) /* ͬ��ʧ��ʱ���ܼ���д����״̬�� */
        return -1; /* ������ѭ����ֹ�� */
    if (r->failed || r->stopping || RECORD_QUEUE == r->count) { /* ��̨���󡢹رջ������о���ĬĬ������ */
        pthread_mutex_unlock(&r->mutex); /* �����֧ͬ���ͷ����� */
        return -1; /* �ϲ��Բ�����ԭ��ر����ӡ� */
    }
    packet = &r->queue[(r->head + r->count) % RECORD_QUEUE]; /* ��ȡ��һ���òۡ� */
    memcpy(packet->data, data, size); /* �������ݣ��������ⲿ������ָ�롣 */
    packet->size = size; /* ����ʵ��֪ͨ���ȡ� */
    packet->mono_ms = mono_ms; /* ���浥������ʱ�䡣 */
    packet->real_ms = real_ms; /* ������������ʱ�䡣 */
    r->count++; /* �������ƺ��ٷ������������� */
    pthread_cond_signal(&r->cond); /* ֪ͨ�������������ݡ� */
    pthread_mutex_unlock(&r->mutex); /* �����ͷŶ��ٽ����� */
    return 0; /* ��֪ͨ�Ѿ��ɶ��г��С� */
}

int recording_failed(struct recording *r)
{
    int failed, ret; /* ������Ͽ��պ�ͬ�������롣 */

    ret = pthread_mutex_lock(&r->mutex); /* ������ͬ����ȡ��̨������ */
    if (ret) /* ͬ������ʧ��Ҳ���ܱ����̨������ */
        return 1; /* ���ն�Ӧֹͣ�� */
    failed = r->failed; /* ȡ���ܱ�����״̬�� */
    pthread_mutex_unlock(&r->mutex); /* ���������ͷš� */
    return failed; /* ���ص�ǰ��̨�Ƿ�ʧ�ܡ� */
}

int recording_stop(struct recording *r, const char *reason, int incomplete)
{
    int failed, ret; /* �����߳̽��������״̬�� */
    void *thread_result = NULL; /* �����̵߳Ĳ��ɻָ�ͬ�������ǡ� */

    ret = pthread_mutex_lock(&r->mutex); /* �����ڷ����ر�ԭ�����־�� */
    if (ret) { /* ͬ��ʧ��ʱ���ܷ��ʿ�������ʹ�õĹ���״̬�� */
        fprintf(stderr, "recording_stop mutex: %s\n", strerror(ret)); /* ʹ�� pthread �����롣 */
        return -1; /* ���ͷ��Կ��ܱ��̷߳��ʵ��ڴ档 */
    }
    snprintf(r->final_reason, sizeof(r->final_reason), "%s", reason); /* ԭ��Ϊ���õ�̶����ڲ��ַ����� */
    r->final_incomplete = incomplete; /* �������쳣����Ϣ�����ļ������ߡ� */
    r->stopping = 1; /* ���ٽ�����֪ͨ�� */
    pthread_cond_signal(&r->cond); /* �����������ſն��С� */
    pthread_mutex_unlock(&r->mutex); /* join ǰ�����ͷ����� */
    ret = pthread_join(r->thread, &thread_result); /* �ȴ�Ψһ�ļ������߲�ȡ��ʧ�ܱ�ǡ� */
    if (ret) { /* �޷�ȷ���߳����˳�ʱ�����ͷ���״̬�� */
        fprintf(stderr, "pthread_join: %s\n", strerror(ret)); /* ��ӡ�������Ӧ�Ĵ��� */
        return -1; /* ����ʹ�ú��ͷš� */
    }
    failed = r->failed || NULL != thread_result; /* join ��ɰ�ȫ��ȡ���ϲ��ϲ��̷߳��ؽ���� */
    pthread_cond_destroy(&r->cond); /* ���յȴ������� */
    pthread_mutex_destroy(&r->mutex); /* ���ջ������� */
    free(r); /* ���ն��к������ġ� */
    return failed ? -1 : 0; /* ��̨ʧ�ܲ��ܱ������ر��ڸǡ� */
}
