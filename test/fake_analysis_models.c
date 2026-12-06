#include "analysis_models.h" /* 替换模型实现，检查同一个分析命令行。 */

#include <errno.h> /* 构造推理失败和取消两种受控场景。 */
#include <stdlib.h> /* 测试后端读取场景开关。 */
#include <string.h> /* 匹配明确的测试模式。 */
#include <time.h> /* 模拟可取消的耗时任务。 */

/* 作用  为分析命令测试提供可识别的运行库版本。
 * 输入  无。
 * 输出  返回指向测试版本标记的静态字符串。 */
const char *analysis_runtime_version(void)
{
    return "synthetic-test-only"; /* 防止测试 JSON 被误认成真实转写。 */
}

/* 作用  在命令行回归中代替真实模型生成句段。
 * 输入  结果流、合成音频、样本数、分析选项和中断标志。
 * 输出  按场景写入模拟结果，成功返回 0，失败返回 -1。 */
int analysis_write_segments(FILE *out, const float *audio, int32_t samples,
                            const struct analysis_options *options,
                            const volatile sig_atomic_t *interrupted)
{
    const char *mode = getenv("SMARTGLASS_ANALYSIS_FIXTURE"); /* 此开关仅存在于测试替身。 */
    const struct timespec wait = {.tv_nsec = 10000000}; /* 每十毫秒查看取消标志。 */

    if (NULL == audio || ANALYSIS_RATE != samples || NULL == options->sensevoice) { /* 核对 CLI 确实提前加载输入与模型路径。 */
        errno = EINVAL; /* 测试调用参数有误。 */
        return -1; /* 不输出伪造的成功。 */
    }
    if (mode && !strcmp(mode, "four") && (4 != options->speaker_count || 2 != options->threads)) { /* 确认显式人数和线程确实传到了模型入口。 */
        errno = EINVAL; /* 让测试捕捉只改输出而没改模型调用的回归。 */
        return -1; /* 不为参数传递失败生成成功记录。 */
    }
    if (mode && !strcmp(mode, "failure")) { /* 在第一个区间写出后模拟失败。 */
        fputs("\n    {\"start_ms\":", out); /* 故意保留不完整的临时结果。 */
        errno = EIO; /* CLI 必须删除尚未发布的半成品。 */
        return -1; /* 不执行正常的 JSON 完成逻辑。 */
    }
    if (mode && !strcmp(mode, "hold")) { /* 用可观察的模拟任务检验锁和取消。 */
        fputs("fixture-ready\n", stderr); /* 提示脚本任务已经持有锁并进入模型。 */
        while (!*interrupted) /* 由测试脚本发送 SIGTERM。 */
            nanosleep(&wait, NULL); /* 模拟低频任务等待，不用 CPU 忙轮询。 */
        errno = EINTR; /* 取消后保留明确失败原因。 */
        return -1; /* 调用者清理临时输出。 */
    }
    if (EOF == fputs("\n    {\"start_ms\": 0, \"end_ms\": 1000, \"speaker\": \"unknown\", \"text\": ", out) ||
        0 > analysis_json_string(out, "synthetic \"fixture\"") || EOF == fputc('}', out)) /* 只输出可供验证的合成文字。 */
        return -1; /* 保留结果文件写入错误。 */
    return 0; /* 合成场景完成。 */
}
