#include <assert.h> /* 核验本地播放状态与归档规则。 */
#include <stdio.h> /* 输出测试结果。 */
#include <string.h> /* 获取合法的合成录音名称。 */
#include <time.h> /* 以有界轮询验证异步进程。 */
#include <unistd.h> /* 关闭测试打开的 WAV。 */
#include "screen_archive.h" /* 使用真实归档验证器。 */
#include "screen_playback.h" /* 使用真实 ALSA 播放器。 */

static void wait_playback(struct screen_playback *playback, enum screen_playback_state state)
{
    struct timespec delay = {.tv_sec = 0, .tv_nsec = 10000000}; /* 模拟事件循环的有限等待。 */
    unsigned int tries; /* 最多等待约三秒。 */

    for (tries = 0; tries < 300 && 0 < playback->pid; tries++) { /* 任务运行时 UI 查询立即返回。 */
        screen_playback_update(playback); /* 使用正式的非阻塞回收路径。 */
        nanosleep(&delay, NULL); /* 让播放进程完成音频搬运。 */
    }
    assert(0 == playback->pid && state == playback->state); /* 防止退出异常被当成播放成功。 */
}

int main(int argc, char **argv)
{
    struct screen_recording items[8]; /* 录音由 shell 测试生成，不读取真实用户音频。 */
    struct screen_recording symlink = {.day = "2026-12-02", .name = "20261202_121003_00001"}; /* 格式正确的符号链接仍然不能播放。 */
    struct screen_playback playback = {0}; /* 开始时没有占用任何声音设备。 */
    size_t count; /* 归档模块检查后的可用记录数。 */
    uint32_t bytes; /* 可播放的单声道 PCM16 字节数。 */
    int fd; /* 只读取已经发布的本地 WAV。 */

    assert(2 == argc); /* 需要临时合成归档目录。 */
    assert(0 == screen_archive_read(argv[1], items, 8, &count) && 7 == count); /* 六条正常 WAV 加一条已验证的恢复前缀。 */
    assert(!strcmp(items[0].day, "2026-12-02") && !strcmp(items[0].name, "20261202_121000_00006")); /* 目录与降序记录均正确。 */
    assert(!items[0].recovered && items[6].recovered); /* 正常文件优先，只有恢复文件时显示恢复标记。 */
    fd = screen_archive_open(argv[1], &items[0], &bytes); /* 播放前重新检查实际文件。 */
    assert(0 <= fd && 640 == bytes && 0 == close(fd)); /* 确认头部长度和状态。 */
    assert(0 > screen_archive_open(argv[1], &symlink, &bytes)); /* 拒绝在选择时读取符号链接。 */
    fd = screen_archive_open(argv[1], &items[6], &bytes); /* 确认播放使用列表中的恢复 WAV。 */
    assert(0 <= fd && 640 == bytes && 0 == close(fd)); /* 恢复前缀采用与原 WAV 相同的校验。 */
    assert(0 == screen_playback_start(&playback, argv[1], &items[0], "null")); /* ALSA 的 null 插件不需要扬声器。 */
    assert(0 > screen_playback_start(&playback, argv[1], &items[0], "null")); /* 未回收前不会开启第二个任务。 */
    wait_playback(&playback, SCREEN_PLAYBACK_IDLE); /* 播放完整时回到空闲态。 */
    assert(0 == screen_playback_start(&playback, argv[1], &items[1], "test_stereo")); /* 把两块不同电平的 WAV 实际写入测试用 PCM 文件。 */
    wait_playback(&playback, SCREEN_PLAYBACK_IDLE); /* shell 将核对左右声道、时长及跨块插值。 */
    assert(screen_playback_range(&playback,argv[1],&items[1],"null",19,41)<0); /* 拒绝超出 40 毫秒录音的区间。 */
    assert(screen_playback_range(&playback,argv[1],&items[1],"null",30,25)<0); /* 拒绝反向边界。 */
    assert(!screen_playback_range(&playback,argv[1],&items[1],"test_interval",20,35)); /* 截取第二个电平的十五毫秒。 */
    wait_playback(&playback,SCREEN_PLAYBACK_IDLE); /* 由下面的文件回环逐样本核对。 */
    assert(0 == screen_playback_start(&playback, argv[1], &items[1], "test_mono")); /* 模拟只接收一声道的原始设备，验证回退。 */
    wait_playback(&playback, SCREEN_PLAYBACK_IDLE); /* shell 将比较单声道输出与原 WAV 的全部采样。 */
    assert(0 == screen_playback_start(&playback, argv[1], &items[0], "smartglass_nonexistent_device")); /* 错误设备也异步打开。 */
    wait_playback(&playback, SCREEN_PLAYBACK_ERROR); /* ALSA 失败应改变界面状态。 */
    assert(0 == screen_playback_start(&playback, argv[1], &items[0], "null")); /* 重新启动测试播放器。 */
    screen_playback_stop(&playback); /* 即使启动瞬间停止也不得遗失。 */
    wait_playback(&playback, SCREEN_PLAYBACK_IDLE); /* 取消后资源回收。 */
    screen_playback_close(&playback); /* 最终清理可在空闲态重复调用。 */
    puts("PASS: panel archive WAV, ALSA null playback, failure and cancellation"); /* 提供 CI 可见的结果。 */
    return 0; /* 所有本地播放检查通过。 */
}
