#include <assert.h> /* 测试失败立即返回非零状态。 */
#include <dirent.h> /* 检查实际生成的日期和片段目录。 */
#include <fcntl.h> /* 只读检查 WAV 文件。 */
#include <stdint.h> /* 明确 WAV 小端字段。 */
#include <stdio.h> /* 输出测试结果。 */
#include <string.h> /* 检查文件名和元数据。 */
#include <sys/stat.h> /* 判断输出文件大小。 */
#include <unistd.h> /* read/close。 */
#include <opus/opus.h> /* 使用库编码人工合成样本，不使用用户录音。 */
#include "protocol.h" /* 被测纯协议函数。 */
#include "recording.h" /* 被测真实后台录音流程。 */

/* 作用  读取合成 WAV 中的小端计数字段。
 * 输入  连续四个字节。
 * 输出  返回 32 位无符号字段值。 */
static uint32_t u32(const uint8_t *data)
{
    return (uint32_t)data[0] | ((uint32_t)data[1] << 8) | ((uint32_t)data[2] << 16) | ((uint32_t)data[3] << 24); /* 独立读取 WAV 小端值。 */
}

/* 作用  核验临时目录中的片段和 WAV 样本数。
 * 输入  测试录音根目录。
 * 输出  通过断言校验归档结果，无返回值。 */
static void inspect_recordings(const char *root)
{
    DIR *days = opendir(root), *clips = NULL; /* 查找后台实际建立的文件夹。 */
    struct dirent *day = NULL, *clip = NULL; /* 目录项只在下一次 readdir 前使用。 */
    char date_path[4096], path[4096], json[1024] = {0}; /* 已知测试路径足够短。 */
    uint8_t header[44]; /* 只读解析真实 WAV 头。 */
    struct stat st = {0}; /* 验证文件长度与 RIFF 数据长度一致。 */
    unsigned int files = 0, frames = 0; /* 汇总真实输出而非只看返回码。 */
    int fd, length; /* 文件句柄和路径格式化长度。 */
    ssize_t size; /* 元数据读取字节数。 */

    assert(NULL != days); /* 生产目录应由后台创建。 */
    while (NULL != (day = readdir(days))) { /* 遍历日期目录。 */
        if ('.' == day->d_name[0]) /* 跳过系统目录项。 */
            continue; /* 不进入父目录。 */
        length = snprintf(date_path, sizeof(date_path), "%s/%s", root, day->d_name); /* 拼接本测试日期目录。 */
        assert(0 < length && sizeof(date_path) > (size_t)length); /* 禁止测试自己截断路径。 */
        clips = opendir(date_path); /* 获取当天的片段列表。 */
        assert(NULL != clips); /* 根目录里只应产生日期目录。 */
        while (NULL != (clip = readdir(clips))) { /* 检查每个独立连续片段。 */
            if ('.' == clip->d_name[0]) /* 跳过 . 和 ..。 */
                continue; /* 不离开测试目录。 */
            length = snprintf(path, sizeof(path), "%s/%s/audio.wav", date_path, clip->d_name); /* 正式文件应已发布。 */
            assert(0 < length && sizeof(path) > (size_t)length); /* 检查路径容量。 */
            fd = open(path, O_RDONLY); /* 读取实际输出内容。 */
            assert(0 <= fd); /* 缺少 WAV 不能算保存成功。 */
            assert(sizeof(header) == read(fd, header, sizeof(header))); /* 标准头必须完整。 */
            assert(0 == fstat(fd, &st)); /* 获得实际文件大小。 */
            assert(!memcmp(header, "RIFF", 4) && !memcmp(header + 8, "WAVE", 4)); /* 验证容器标识。 */
            assert(16000 == u32(header + 24) && 1 == header[22] && 16 == header[34]); /* 验证采样率、单声道和位深。 */
            assert(st.st_size == (off_t)u32(header + 40) + 44); /* 不能发布长度伪正常的 WAV。 */
            assert(0 == u32(header + 40) % (AUDIO_SAMPLES * 2)); /* 数据长度必须是完整 20ms 帧。 */
            frames += u32(header + 40) / (AUDIO_SAMPLES * 2); /* 独立汇总已发布帧数。 */
            assert(0 == close(fd)); /* 测试同样回收描述符。 */
            length = snprintf(path, sizeof(path), "%s/%s/metadata.json", date_path, clip->d_name); /* 读取对应完整性信息。 */
            assert(0 < length && sizeof(path) > (size_t)length); /* 检查路径容量。 */
            fd = open(path, O_RDONLY); /* 不修改元数据。 */
            assert(0 <= fd); /* 每个 WAV 应有状态记录。 */
            size = read(fd, json, sizeof(json) - 1); /* 为字符串结束符预留空间。 */
            assert(0 < size); /* 不接受空元数据。 */
            json[size] = '\0'; /* 便于检查受控 JSON 字段。 */
            assert(NULL != strstr(json, "\"status\": \"ready\"")); /* 正式文件的状态必须匹配。 */
            assert(NULL != strstr(json, "\"incomplete\": true")); /* 异常边界不能被静默抹除。 */
            assert(0 == close(fd)); /* 释放元数据句柄。 */
            files++; /* 累计完成的独立片段。 */
        }
        assert(0 == closedir(clips)); /* 释放片段目录流。 */
    }
    assert(0 == closedir(days)); /* 释放日期目录流。 */
    assert(3 == files && 5 == frames); /* 缺包/重复/倒序/坏包后只保存五个真正的新包。 */
}

/* 作用  运行音频序号、分段和写盘的回归。
 * 输入  命令行指定的临时根目录。
 * 输出  通过返回 0，断言失败终止。 */
int main(int argc, char **argv)
{
    OpusEncoder *encoder = NULL; /* 仅为测试生成固定单声道音频。 */
    struct recording *recording = NULL; /* 使用真实线程和真实文件实现。 */
    opus_int16 pcm[AUDIO_SAMPLES] = {0}; /* 人工静音不包含用户声音。 */
    uint8_t packet[AUDIO_PACKET_MAX] = {0}, command; /* 生成通知及验证控制映射。 */
    uint16_t sequence, order[] = {65534, 65535, 0, 2, 2, 1, 3}; /* 包含回绕、缺口、重复和旧包。 */
    unsigned int missing; /* 缺口数量的独立断言。 */
    int error, size; /* 编码库错误和负载长度。 */
    size_t i; /* 各测试包下标。 */
    int64_t mono = recording_clock_ms(0), real = recording_clock_ms(1); /* 当前测试的两种时钟。 */

    assert(2 == argc); /* 临时输出根目录由 shell 包装提供。 */
    assert(protocol_address_valid("02:00:00:00:00:01")); /* 使用明确的本地管理测试地址。 */
    assert(!protocol_address_valid("../not-an-address")); /* 路径文本不能成为设备参数。 */
    assert(0 == protocol_control("start", &command) && 0x30 == command); /* 验证真实控制字节。 */
    assert(0 > protocol_control("compat", &command)); /* 不把未知操作变成 0x33。 */
    assert(SEQUENCE_NEXT == protocol_sequence(65535, 0, &missing)); /* 验证包号回绕。 */
    assert(SEQUENCE_GAP == protocol_sequence(0, 2, &missing) && 1 == missing); /* 验证缺包数量。 */
    assert(SEQUENCE_DUPLICATE == protocol_sequence(2, 2, &missing)); /* 重复包不能再次保存。 */
    assert(SEQUENCE_OLD == protocol_sequence(2, 1, &missing)); /* 旧包不能倒序拼接。 */
    encoder = opus_encoder_create(AUDIO_RATE, 1, OPUS_APPLICATION_VOIP, &error); /* 创建合成音频编码器。 */
    assert(NULL != encoder && OPUS_OK == error); /* 检查库初始化。 */
    assert(OPUS_OK == opus_encoder_ctl(encoder, OPUS_SET_BITRATE(32000))); /* 码率与眼镜目标一致。 */
    size = opus_encode(encoder, pcm, AUDIO_SAMPLES, packet + 3, AUDIO_PACKET_MAX - 3); /* 创建合法 20ms 负载。 */
    assert(0 < size); /* 合成编码失败不能继续测试接收。 */
    assert(0 == protocol_audio(packet, (size_t)size + 3, &sequence)); /* 验证通知结构可被接受。 */
    packet[2] = 1; /* 构造不支持的分片号。 */
    assert(0 > protocol_audio(packet, (size_t)size + 3, &sequence)); /* 不能误接受分片。 */
    packet[2] = 0; /* 恢复合法通知结构。 */
    assert(0 == recording_start(&recording, argv[1], RECORDING_DEFAULT_SEGMENT_SECONDS * (AUDIO_RATE / AUDIO_SAMPLES), 1)); /* 临时录像采用较低的测试余量，并保持默认换卷阈值。 */
    assert(0 > recording_post(recording, packet, AUDIO_PACKET_MAX + 1, mono, real)); /* 拒绝超长输入且不越界复制。 */
    for (i = 0; i < sizeof(order) / sizeof(order[0]); i++) { /* 顺序投递异常序列。 */
        packet[0] = (uint8_t)order[i]; /* 包号低字节。 */
        packet[1] = (uint8_t)(order[i] >> 8); /* 包号高字节。 */
        if (6 == i) /* 在最后一个新包前插入坏包。 */
            assert(0 == recording_post(recording, packet, 3, mono + (int64_t)i * 20, real)); /* 坏包由协议所有者拒绝并记边界。 */
        assert(0 == recording_post(recording, packet, (size_t)size + 3, mono + (int64_t)i * 20, real)); /* 投递通知副本。 */
    }
    assert(0 == recording_stop(recording, "test_end", 1)); /* 排空之后再检查文件。 */
    inspect_recordings(argv[1]); /* 验证真正产生的目录、WAV 和元数据。 */
    opus_encoder_destroy(encoder); /* 释放合成音频编码器。 */
    printf("PASS: protocol, WAV sample counts and discontinuity segmentation\n"); /* 汇总行为验证结果。 */
    return 0; /* 所有断言都通过。 */
}
