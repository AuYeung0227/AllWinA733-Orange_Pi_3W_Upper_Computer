#include "wav_layout.h" /* 使用接收端和屏幕共同使用的 WAV 校验接口。 */
#include <inttypes.h> /* 用可移植的格式打印 32 位样本数。 */
#include <stdio.h> /* 只读打开录音并报告解析结果。 */

/* 作用  演示如何读取已归档 WAV 的 PCM 位置、样本数与时长。
 * 输入  命令行中一个 16 kHz 单声道 PCM16 WAV 文件的路径。
 * 输出  打印偏移、样本数与秒数，成功返回 0，文件错误返回 1，用法错误返回 2。 */
int main(int argc, char **argv)
{
    FILE *file; /* 当前进程持有的只读文件流。 */
    long offset; /* 文件开头到 PCM 数据的字节数。 */
    uint32_t bytes; /* 经过校验的 PCM 正文字节数。 */
    int result = 1; /* 遇到文件错误时保留失败退出码。 */

    if (2 != argc) { /* 程序名之后只接受一个 WAV 路径。 */
        fprintf(stderr, "用法：%s 录音.wav\n", argv[0]); /* 提示如何指定现有录音。 */
        return 2; /* 区分参数问题与文件读取问题。 */
    }
    file = fopen(argv[1], "rb"); /* 以只读方式打开文件，保留录音原件。 */
    if (NULL == file) { /* 路径不存在或没有读取权限。 */
        perror(argv[1]); /* 打印系统给出的打开失败原因。 */
        return 1; /* 此时没有文件需要关闭。 */
    }
    if (0 == wav_layout(file, &offset, &bytes)) { /* 校验 RIFF、PCM 格式及正文边界。 */
        printf("PCM 偏移 %ld 字节，样本 %" PRIu32 "，时长 %.3f 秒\n", offset, bytes / 2, bytes / 32000.0); /* 每个样本 2 字节，每秒 16000 个样本。 */
        result = 0; /* 已得到完整、有效的音频布局。 */
    } else { /* 解析器会拒绝损坏或不支持的 WAV。 */
        perror(argv[1]); /* 显示文件格式或读取错误。 */
    }
    if (0 != fclose(file)) { /* 所有打开成功的路径都在这里关闭。 */
        perror(argv[1]); /* 报告关闭时出现的系统错误。 */
        result = 1; /* 让调用方知道文件操作未正常完成。 */
    }
    return result; /* 返回读取及关闭的最终结果。 */
}
